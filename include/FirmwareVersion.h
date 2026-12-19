#pragma once

// Controller firmware version, shown in the web UI and /api/status. Bump it for every release so an
// over-the-air update can be told apart from the firmware it replaces.
// A build can override it (e.g. -DKILN_FIRMWARE_VERSION=\"0.5.1-test\") to make test images.
#ifndef KILN_FIRMWARE_VERSION
#define KILN_FIRMWARE_VERSION "0.6.0"
#endif
