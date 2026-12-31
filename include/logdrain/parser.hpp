#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace logdrain {

enum class LogLevel {
    Unknown,
    Trace,
    Debug,
    Info,
    Warn,
    Error,
    Fatal,
};

struct ParserConfig {
    std::size_t max_line_length = 16384;
    std::size_t max_tokens = 256;
};

struct ParsedLog {
    std::string raw_line;
    std::string timestamp;
    LogLevel level = LogLevel::Unknown;
    std::optional<double> latency_ms;
    std::vector<std::string> tokens;
    std::string masked_message;
    bool truncated = false;

    bool is_error() const noexcept {
        return level == LogLevel::Error || level == LogLevel::Fatal;
    }
};

std::string_view level_to_string(LogLevel level) noexcept;
std::string mask_token(std::string_view token);
std::optional<ParsedLog> parse_line(std::string_view line, const ParserConfig& config = {});
std::string json_escape(std::string_view input);

}
