/**
 * @file log.hpp
 * @brief Structured Key-Value Logger Utility
 *
 * Implements thread-safe structured logging with an atomic registry to
 * pipe logging events back to host environments (e.g. Godot engine log console
 * or browser console handlers).
 */
#pragma once

#include <iostream>
#include <sstream>
#include <string>
#include <atomic>

namespace Gaze {

enum class LogLevel {
    INFO = 0,
    WARNING = 1,
    ERROR = 2,
};

// Raw callback signature for atomic registry: void(LogLevel level, const char* msg)
using LogHandler = void(*)(LogLevel, const char*);

inline std::atomic<LogHandler>& get_log_handler() {
    static std::atomic<LogHandler> handler{nullptr};
    return handler;
}

inline void register_log_handler(LogHandler handler) {
    get_log_handler().store(handler, std::memory_order_release);
}

inline void log_kv_impl(LogLevel level, std::stringstream& ss) {
    std::string msg = ss.str();
    LogHandler handler = get_log_handler().load(std::memory_order_acquire);
    if (handler) {
        handler(level, msg.c_str());
    } else {
        std::ostream& os = (level == LogLevel::ERROR) ? std::cerr : std::cout;
        os << msg << "\n" << std::flush;
    }
}

template<typename K, typename V, typename... Args>
void log_kv_impl(LogLevel level, std::stringstream& ss, const K& key, const V& val, const Args&... args) {
    ss << " " << key << "=" << val;
    log_kv_impl(level, ss, args...);
}

inline std::atomic<int>& get_log_verbosity() {
    static std::atomic<int> verbosity{1}; // default to 1 (standard)
    return verbosity;
}

inline void set_log_verbosity(int level) {
    get_log_verbosity().store(level, std::memory_order_release);
}

template<typename... Args>
void log_info(int level, const std::string& event, const Args&... args) {
    if (get_log_verbosity().load(std::memory_order_acquire) >= level) {
        std::stringstream ss;
        ss << "[INFO] event=" << event;
        log_kv_impl(LogLevel::INFO, ss, args...);
    }
}

template<typename... Args>
void log_info(const std::string& event, const Args&... args) {
    log_info(1, event, args...);
}

template<typename... Args>
void log_warning(const std::string& event, const Args&... args) {
    std::stringstream ss;
    ss << "[WARNING] event=" << event;
    log_kv_impl(LogLevel::WARNING, ss, args...);
}

template<typename... Args>
void log_error(const std::string& event, const Args&... args) {
    std::stringstream ss;
    ss << "[ERROR] event=" << event;
    log_kv_impl(LogLevel::ERROR, ss, args...);
}

} // namespace Gaze
