#include "UploadGuard.h"

#include <Arduino.h>
#include <esp_task_wdt.h>
#include <esp_timer.h>
#include <lwip/sockets.h>

namespace {
esp_timer_handle_t stallTimer = nullptr;
volatile bool active = false;
volatile bool cutOff = false;
volatile int socketFd = -1;
volatile uint32_t lastDataMs = 0;

void checkStall(void*) {
    if (active && !cutOff && socketFd >= 0 && millis() - lastDataMs > kUploadStallTimeoutMs) {
        cutOff = true;
        shutdown(socketFd, SHUT_RDWR); // the web server sees the client disconnect and aborts the upload
    }
}
}

namespace UploadGuard {

void begin(int fd) {
    if (stallTimer == nullptr) {
        esp_timer_create_args_t args = {};
        args.callback = checkStall;
        args.name = "upload_stall";
        esp_timer_create(&args, &stallTimer);
    }
    socketFd = fd;
    lastDataMs = millis();
    cutOff = false;
    active = true;
    esp_task_wdt_init(kUploadWatchdogTimeoutSeconds, true);
    esp_task_wdt_reset();
    if (stallTimer != nullptr) {
        esp_timer_stop(stallTimer);
        esp_timer_start_periodic(stallTimer, 1000000ULL);
    }
}

void noteData() {
    lastDataMs = millis();
    esp_task_wdt_reset();
}

void end() {
    if (!active) {
        return;
    }
    active = false;
    socketFd = -1;
    if (stallTimer != nullptr) {
        esp_timer_stop(stallTimer);
    }
    esp_task_wdt_reset();
    esp_task_wdt_init(kLoopWatchdogTimeoutSeconds, true);
}

bool stalled() {
    return cutOff;
}

}
