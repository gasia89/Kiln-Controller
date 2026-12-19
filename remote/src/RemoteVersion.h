#pragma once

// Remote firmware version, reported to the kiln in every heartbeat and shown on its firmware page.
// Bump it for every release. A build can override it (e.g. -DREMOTE_FIRMWARE_VERSION=\"0.2.1-test\").
#ifndef REMOTE_FIRMWARE_VERSION
#define REMOTE_FIRMWARE_VERSION "0.2.0"
#endif
