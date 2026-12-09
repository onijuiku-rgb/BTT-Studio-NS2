#include "logger.h"

#include "hk/diag/diag.h"
#include "hk/diag/ipclogger.h"

#if HK_PLATFORM_SWITCH2
# include "src/s2/S2.h"
#endif

#include "sead/heap/seadDisposer.h"
#include "sead/heap/seadHeap.h"

#include <cstdarg>
#include <cstdio>
#include <cstring>

BTT_SINGLETON_IMPL(Logger);

// Switch 2: no IPC log sink reaches the game there; lines go out over UDP (src/s2/UdpLog.cpp).
static void writeLine(const char* line) {
#if HK_PLATFORM_SWITCH2
    btt::s2::logLine(line);
#else
    hk::diag::logLine("%s", line);
#endif
}

void Logger::init(sead::Heap* heap) {
#if !HK_PLATFORM_SWITCH2
    hk::diag::ipclogger::IpcLogger::initialize();
#endif

    writeLine("\n\n\nBTT-Stuido --- Logger Initialized");
}

void Logger::log(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    log(LogType::LogInfo, fmt, args);
    va_end(args);
}

void Logger::log(Logger::LogType type, const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);

    char buffer[0x400];

    switch (type) {
    case LogType::LogInfo: snprintf(buffer, sizeof(buffer), "\x1b[1;32m[INFO] \x1b[0m"); break;
    case LogType::LogErr: snprintf(buffer, sizeof(buffer), "\x1b[1;31m[ERROR] \x1b[0m"); break;
    case LogType::LogWarn: snprintf(buffer, sizeof(buffer), "\x1b[1;33m[WARN] \x1b[0m"); break;
    }

    vsnprintf(buffer + strlen(buffer), sizeof(buffer) - strlen(buffer), fmt, args);
    va_end(args);

    writeLine(buffer);
}

void Logger::log(Logger::LogType type, const char* fmt, va_list args) {
    char buffer[0x400];

    switch (type) {
    case LogType::LogInfo: snprintf(buffer, sizeof(buffer), "[INFO] "); break;
    case LogType::LogErr: snprintf(buffer, sizeof(buffer), "[ERROR] "); break;
    case LogType::LogWarn: snprintf(buffer, sizeof(buffer), "[WARN] "); break;
    }

    vsnprintf(buffer + strlen(buffer), sizeof(buffer) - strlen(buffer), fmt, args);

    writeLine(buffer);
}
