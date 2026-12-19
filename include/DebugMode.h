#pragma once

// Per-device debug mode, switched at runtime and saved in NVS (namespace "debug") so it survives a
// restart, which is when some problems show up. Set from the Web UI (POST /api/debug/mode) or from
// the paired remote's Settings screen (RemoteCommand::SetDebugMode). Off by default.
//
// While it is off, debugging aids cost nothing at runtime: no live log buffer, no SD operation timing,
// no periodic temperature lines in the log, and the /api/debug routes refuse (403). The code is always
// in the firmware (about 10 KB of flash) so it can be turned on without reflashing.
namespace DebugMode {

void begin(); // loads the saved setting; call once after debugLog.begin()
bool enabled();
void set(bool enabled); // saves it; logs the change

}
