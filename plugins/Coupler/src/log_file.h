// log_file.h - Coupler's own log, "coupler-log.txt" in its plugin folder (2.6). The MPC shows no plugin output, so
// what Coupler did (plugins found, loads, ALSA ports linked, notes passed on) is written here for a player to send.
// Never call it from the audio thread: it takes a lock and writes a file.
#pragma once
#include "mpc_plugin.h"

#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <string>

namespace lanes {

inline std::mutex& logMutex() { static std::mutex m; return m; }
inline std::string& logPath() { static std::string p; return p; }

// Start the log at `path` (once per MPC run: later calls keep the same file). A log over 256 KB starts again.
inline void logOpen(const std::string& path, const char* header)
{
    std::lock_guard<std::mutex> lk(logMutex());
    if (!logPath().empty()) return;
    logPath() = path;
    FILE* f = std::fopen(path.c_str(), "rb");
    long size = 0;
    if (f) { std::fseek(f, 0, SEEK_END); size = std::ftell(f); std::fclose(f); }
    f = std::fopen(path.c_str(), size > 256 * 1024 ? "wb" : "ab");
    if (f) { std::fprintf(f, "\n==== %s ====\n", header); std::fclose(f); }
}

// A line in the log (and on stderr, like mpc::log), stamped with seconds since the log opened.
inline void clog(const char* fmt, ...)
{
    char buf[1024];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    mpc::log("%s", buf);
    static const auto t0 = std::chrono::steady_clock::now();
    const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::lock_guard<std::mutex> lk(logMutex());
    if (logPath().empty()) return;
    if (FILE* f = std::fopen(logPath().c_str(), "ab")) { std::fprintf(f, "%9.2f %s\n", t, buf); std::fclose(f); }
}

}  // namespace lanes
