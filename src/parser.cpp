#include "logdrain/parser.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>

namespace logdrain {

namespace {

bool is_hex_digit(char c) noexcept {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

bool is_ascii_digit(char c) noexcept {
    return c >= '0' && c <= '9';
}

bool is_ascii_alpha(char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

std::string to_lower_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

bool parse_octet(std::string_view s, std::size_t& pos) noexcept {
    if (pos >= s.size() || !is_ascii_digit(s[pos])) {
        return false;
    }
    std::size_t start = pos;
    int value = 0;
    while (pos < s.size() && is_ascii_digit(s[pos])) {
        value = value * 10 + (s[pos] - '0');
        ++pos;
        if (pos - start > 3 || value > 255) {
            return false;
        }
    }
    if (pos - start > 1 && s[start] == '0') {
        return false;
    }
    return true;
}

bool is_port_suffix(std::string_view s) noexcept {
    if (s.empty() || s.size() > 5) {
        return false;
    }
    int port = 0;
    for (char c : s) {
        if (!is_ascii_digit(c)) {
            return false;
        }
        port = port * 10 + (c - '0');
    }
    return port >= 1 && port <= 65535;
}

bool is_ipv4_address(std::string_view s) noexcept {
    std::size_t pos = 0;
    for (int i = 0; i < 4; ++i) {
        if (!parse_octet(s, pos)) {
            return false;
        }
        if (i < 3) {
            if (pos >= s.size() || s[pos] != '.') {
                return false;
            }
            ++pos;
        }
    }
    if (pos == s.size()) {
        return true;
    }
    if (s[pos] == ':') {
        return is_port_suffix(s.substr(pos + 1));
    }
    return false;
}

bool is_ipv6_address(std::string_view s) noexcept {
    if (s.size() >= 2 && s.front() == '[') {
        auto close = s.find(']');
        if (close == std::string_view::npos) {
            return false;
        }
        std::string_view inner = s.substr(1, close - 1);
        std::string_view rest = s.substr(close + 1);
        if (!rest.empty() && (rest[0] != ':' || !is_port_suffix(rest.substr(1)))) {
            return false;
        }
        s = inner;
    }

    auto zone = s.find('%');
    if (zone != std::string_view::npos) {
        s = s.substr(0, zone);
    }

    if (s.size() < 2 || s.find(':') == std::string_view::npos) {
        return false;
    }

    bool seen_double_colon = false;
    int groups = 0;
    std::size_t pos = 0;

    if (s.size() >= 2 && s[0] == ':' && s[1] == ':') {
        seen_double_colon = true;
        pos = 2;
        if (pos == s.size()) {
            return true;
        }
    } else if (s[0] == ':') {
        return false;
    }

    while (pos < s.size()) {
        std::size_t next = s.find(':', pos);
        std::string_view part = (next == std::string_view::npos) ? s.substr(pos) : s.substr(pos, next - pos);

        if (part.find('.') != std::string_view::npos) {
            if (next != std::string_view::npos || !is_ipv4_address(part)) {
                return false;
            }
            groups += 2;
            break;
        }

        if (part.empty() || part.size() > 4) {
            return false;
        }
        for (char c : part) {
            if (!is_hex_digit(c)) {
                return false;
            }
        }
        ++groups;

        if (next == std::string_view::npos) {
            break;
        }
        pos = next + 1;
        if (pos < s.size() && s[pos] == ':') {
            if (seen_double_colon) {
                return false;
            }
            seen_double_colon = true;
            ++pos;
            if (pos == s.size()) {
                break;
            }
        } else if (pos == s.size()) {
            return false;
        }
    }

    if (seen_double_colon) {
        return groups < 8;
    }
    return groups == 8;
}

bool is_uuid(std::string_view s) noexcept {
    if (s.size() != 36) {
        return false;
    }
    for (std::size_t i = 0; i < 36; ++i) {
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (s[i] != '-') {
                return false;
            }
        } else if (!is_hex_digit(s[i])) {
            return false;
        }
    }
    return true;
}

bool is_hex_token(std::string_view s) noexcept {
    if (s.size() >= 3 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        for (std::size_t i = 2; i < s.size(); ++i) {
            if (!is_hex_digit(s[i])) {
                return false;
            }
        }
        return true;
    }
    if (s.size() < 8) {
        return false;
    }
    bool has_alpha = false;
    for (char c : s) {
        if (!is_hex_digit(c)) {
            return false;
        }
        if ((c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')) {
            has_alpha = true;
        }
    }
    return has_alpha || s.size() >= 16;
}

bool parse_number_prefix(std::string_view s, std::size_t& end_pos, double& out_val) noexcept {
    std::size_t pos = 0;
    if (pos < s.size() && (s[pos] == '+' || s[pos] == '-')) {
        ++pos;
    }
    std::size_t digits = 0;
    while (pos < s.size() && is_ascii_digit(s[pos])) {
        ++pos;
        ++digits;
    }
    if (pos < s.size() && s[pos] == '.') {
        ++pos;
        std::size_t frac = 0;
        while (pos < s.size() && is_ascii_digit(s[pos])) {
            ++pos;
            ++frac;
        }
        if (frac == 0) {
            return false;
        }
        digits += frac;
    }
    if (digits == 0) {
        return false;
    }
    if (pos < s.size() && (s[pos] == 'e' || s[pos] == 'E')) {
        std::size_t exp_pos = pos + 1;
        if (exp_pos < s.size() && (s[exp_pos] == '+' || s[exp_pos] == '-')) {
            ++exp_pos;
        }
        std::size_t exp_digits = 0;
        while (exp_pos < s.size() && is_ascii_digit(s[exp_pos])) {
            ++exp_pos;
            ++exp_digits;
        }
        if (exp_digits > 0) {
            pos = exp_pos;
        }
    }

    std::string buf(s.substr(0, pos));
    char* end = nullptr;
    double val = std::strtod(buf.c_str(), &end);
    if (end == buf.c_str() || !std::isfinite(val)) {
        return false;
    }
    end_pos = pos;
    out_val = val;
    return true;
}

bool is_known_unit(std::string_view suffix) noexcept {
    std::string lower = to_lower_ascii(suffix);
    return lower == "ms" || lower == "us" || lower == "ns" || lower == "s" ||
           lower == "b" || lower == "kb" || lower == "mb" || lower == "gb" ||
           lower == "tb" || lower == "%";
}

std::optional<double> parse_duration_ms(std::string_view s) noexcept {
    std::size_t end_pos = 0;
    double val = 0.0;
    if (!parse_number_prefix(s, end_pos, val) || val < 0.0) {
        return std::nullopt;
    }
    std::string unit = to_lower_ascii(s.substr(end_pos));
    if (unit == "ms") {
        return val;
    }
    if (unit == "us") {
        return val / 1000.0;
    }
    if (unit == "ns") {
        return val / 1000000.0;
    }
    if (unit == "s") {
        return val * 1000.0;
    }
    return std::nullopt;
}

bool is_latency_key(std::string_view key) noexcept {
    std::string lower = to_lower_ascii(key);
    return lower == "latency" || lower == "latency_ms" || lower == "duration" ||
           lower == "duration_ms" || lower == "elapsed" || lower == "elapsed_ms" ||
           lower == "rt" || lower == "took" || lower == "response_time";
}

std::string mask_value(std::string_view value) {
    if (value.empty()) {
        return {};
    }
    if (is_uuid(value)) {
        return "<UUID>";
    }
    if (is_ipv4_address(value) || is_ipv6_address(value)) {
        return "<IP>";
    }
    if (is_hex_token(value)) {
        return "<HEX>";
    }
    std::size_t num_end = 0;
    double unused = 0.0;
    if (parse_number_prefix(value, num_end, unused)) {
        std::string_view suffix = value.substr(num_end);
        if (suffix.empty()) {
            return "<NUM>";
        }
        if (is_known_unit(suffix)) {
            std::string out = "<NUM>";
            out.append(suffix);
            return out;
        }
    }
    return std::string(value);
}

bool is_month_abbr(std::string_view s) noexcept {
    if (s.size() != 3) {
        return false;
    }
    static constexpr const char* kMonths[] = {
        "jan", "feb", "mar", "apr", "may", "jun",
        "jul", "aug", "sep", "oct", "nov", "dec"
    };
    std::string lower = to_lower_ascii(s);
    for (const char* m : kMonths) {
        if (lower == m) {
            return true;
        }
    }
    return false;
}

bool matches_digits(std::string_view s, std::size_t pos, std::size_t count) noexcept {
    if (pos + count > s.size()) {
        return false;
    }
    for (std::size_t i = 0; i < count; ++i) {
        if (!is_ascii_digit(s[pos + i])) {
            return false;
        }
    }
    return true;
}

bool matches_time_hms(std::string_view s, std::size_t pos) noexcept {
    return matches_digits(s, pos, 2) && pos + 8 <= s.size() &&
           s[pos + 2] == ':' && matches_digits(s, pos + 3, 2) &&
           s[pos + 5] == ':' && matches_digits(s, pos + 6, 2);
}

std::string_view extract_timestamp(std::string_view line, std::size_t& advance) noexcept {
    advance = 0;
    if (line.size() >= 19 &&
        matches_digits(line, 0, 4) && line[4] == '-' &&
        matches_digits(line, 5, 2) && line[7] == '-' &&
        matches_digits(line, 8, 2) &&
        (line[10] == 'T' || line[10] == ' ' || line[10] == 't') &&
        matches_time_hms(line, 11)) {
        std::size_t pos = 19;
        if (pos < line.size() && (line[pos] == '.' || line[pos] == ',')) {
            ++pos;
            while (pos < line.size() && is_ascii_digit(line[pos])) {
                ++pos;
            }
        }
        if (pos < line.size() && (line[pos] == 'Z' || line[pos] == 'z')) {
            ++pos;
        } else if (pos + 5 <= line.size() && (line[pos] == '+' || line[pos] == '-') &&
                   matches_digits(line, pos + 1, 2)) {
            std::size_t tz_pos = pos + 3;
            if (tz_pos < line.size() && line[tz_pos] == ':') {
                ++tz_pos;
            }
            if (matches_digits(line, tz_pos, 2)) {
                pos = tz_pos + 2;
            }
        }
        advance = pos;
        return line.substr(0, pos);
    }

    if (line.size() >= 15 && is_month_abbr(line.substr(0, 3)) && line[3] == ' ') {
        std::size_t pos = 4;
        while (pos < line.size() && line[pos] == ' ') {
            ++pos;
        }
        std::size_t day_digits = 0;
        while (pos < line.size() && is_ascii_digit(line[pos])) {
            ++pos;
            ++day_digits;
        }
        if (day_digits >= 1 && day_digits <= 2 && pos < line.size() && line[pos] == ' ') {
            ++pos;
            if (matches_time_hms(line, pos)) {
                advance = pos + 8;
                return line.substr(0, advance);
            }
        }
    }

    return {};
}

LogLevel parse_level_token(std::string_view token) noexcept {
    while (!token.empty() && (token.front() == '[' || token.front() == '(')) {
        token.remove_prefix(1);
    }
    while (!token.empty() && (token.back() == ']' || token.back() == ')' ||
                              token.back() == ':' || token.back() == ',')) {
        token.remove_suffix(1);
    }
    if (token.empty() || token.size() > 12) {
        return LogLevel::Unknown;
    }
    std::string lower = to_lower_ascii(token);
    if (lower == "trace") return LogLevel::Trace;
    if (lower == "debug" || lower == "dbg") return LogLevel::Debug;
    if (lower == "info" || lower == "inf") return LogLevel::Info;
    if (lower == "warn" || lower == "warning" || lower == "wrn") return LogLevel::Warn;
    if (lower == "error" || lower == "err") return LogLevel::Error;
    if (lower == "fatal" || lower == "crit" || lower == "critical") return LogLevel::Fatal;
    return LogLevel::Unknown;
}

bool is_path_segment_numeric_or_id(std::string_view seg) noexcept {
    if (seg.empty()) {
        return false;
    }
    if (is_uuid(seg) || is_hex_token(seg)) {
        return true;
    }
    for (char c : seg) {
        if (!is_ascii_digit(c)) {
            return false;
        }
    }
    return true;
}

std::string mask_path(std::string_view token) {
    std::string out;
    out.reserve(token.size());
    std::size_t pos = 0;
    while (pos < token.size()) {
        std::size_t slash = token.find('/', pos);
        if (slash == std::string_view::npos) {
            std::string_view seg = token.substr(pos);
            out.append(is_path_segment_numeric_or_id(seg) ? mask_value(seg) : seg);
            break;
        }
        std::string_view seg = token.substr(pos, slash - pos);
        if (is_path_segment_numeric_or_id(seg)) {
            out.append(mask_value(seg));
        } else {
            out.append(seg);
        }
        out.push_back('/');
        pos = slash + 1;
    }
    return out;
}

}  // namespace

std::string_view level_to_string(LogLevel level) noexcept {
    switch (level) {
        case LogLevel::Trace: return "TRACE";
        case LogLevel::Debug: return "DEBUG";
        case LogLevel::Info: return "INFO";
        case LogLevel::Warn: return "WARN";
        case LogLevel::Error: return "ERROR";
        case LogLevel::Fatal: return "FATAL";
        case LogLevel::Unknown: return "UNKNOWN";
    }
    return "UNKNOWN";
}

std::string mask_token(std::string_view token) {
    if (token.empty()) {
        return {};
    }

    if (token.front() == '[' && is_ipv6_address(token)) {
        return "<IP>";
    }

    std::size_t lead = 0;
    while (lead < token.size() && (token[lead] == '(' || token[lead] == '[' ||
                                   token[lead] == '{' || token[lead] == '"')) {
        ++lead;
    }
    std::size_t tail = token.size();
    while (tail > lead && (token[tail - 1] == ')' || token[tail - 1] == ']' ||
                           token[tail - 1] == '}' || token[tail - 1] == ',' ||
                           token[tail - 1] == ';' || token[tail - 1] == '"')) {
        --tail;
    }

    if (lead >= tail) {
        return std::string(token);
    }

    std::string_view prefix = token.substr(0, lead);
    std::string_view core = token.substr(lead, tail - lead);
    std::string_view suffix = token.substr(tail);

    std::string masked;
    auto eq_pos = core.find('=');
    if (eq_pos != std::string_view::npos && eq_pos > 0 && eq_pos + 1 < core.size()) {
        std::string_view key = core.substr(0, eq_pos);
        std::string_view val = core.substr(eq_pos + 1);
        masked.reserve(key.size() + 1 + val.size());
        masked.append(key);
        masked.push_back('=');
        if (!val.empty() && val.front() == '/') {
            masked.append(mask_path(val));
        } else {
            masked.append(mask_value(val));
        }
    } else if (!core.empty() && core.front() == '/' && core.size() > 1) {
        masked = mask_path(core);
    } else {
        masked = mask_value(core);
        if (masked == core && core.back() == ':') {
            std::string_view trimmed = core.substr(0, core.size() - 1);
            std::string inner = mask_value(trimmed);
            if (inner != trimmed) {
                masked = inner;
                masked.push_back(':');
            }
        }
    }

    std::string result;
    result.reserve(prefix.size() + masked.size() + suffix.size());
    result.append(prefix);
    result.append(masked);
    result.append(suffix);
    return result;
}

std::optional<ParsedLog> parse_line(std::string_view line, const ParserConfig& config) {
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n' ||
                             line.back() == ' ' || line.back() == '\t')) {
        line.remove_suffix(1);
    }
    std::size_t start = 0;
    while (start < line.size() && (line[start] == ' ' || line[start] == '\t')) {
        ++start;
    }
    line.remove_prefix(start);

    if (line.empty()) {
        return std::nullopt;
    }

    ParsedLog out;
    if (line.size() > config.max_line_length) {
        line = line.substr(0, config.max_line_length);
        out.truncated = true;
    }
    out.raw_line.assign(line);

    std::size_t ts_len = 0;
    std::string_view ts = extract_timestamp(line, ts_len);
    std::string_view body = line;
    if (ts_len > 0) {
        out.timestamp.assign(ts);
        body = line.substr(ts_len);
    }

    std::vector<std::string_view> raw_tokens;
    std::size_t pos = 0;
    while (pos < body.size() && raw_tokens.size() < config.max_tokens) {
        while (pos < body.size() && std::isspace(static_cast<unsigned char>(body[pos]))) {
            ++pos;
        }
        if (pos >= body.size()) {
            break;
        }
        std::size_t tok_start = pos;
        while (pos < body.size() && !std::isspace(static_cast<unsigned char>(body[pos]))) {
            ++pos;
        }
        raw_tokens.push_back(body.substr(tok_start, pos - tok_start));
    }

    if (raw_tokens.empty() && out.timestamp.empty()) {
        return std::nullopt;
    }

    std::size_t msg_start = 0;
    if (!raw_tokens.empty()) {
        LogLevel detected = parse_level_token(raw_tokens[0]);
        if (detected != LogLevel::Unknown) {
            out.level = detected;
            msg_start = 1;
        } else {
            for (std::size_t i = 0; i < std::min<std::size_t>(raw_tokens.size(), 4); ++i) {
                std::string_view tok = raw_tokens[i];
                auto eq = tok.find('=');
                if (eq != std::string_view::npos && eq + 1 < tok.size()) {
                    std::string key = to_lower_ascii(tok.substr(0, eq));
                    if (key == "level" || key == "lvl" || key == "severity") {
                        LogLevel kv_lvl = parse_level_token(tok.substr(eq + 1));
                        if (kv_lvl != LogLevel::Unknown) {
                            out.level = kv_lvl;
                            break;
                        }
                    }
                }
                LogLevel inner = parse_level_token(tok);
                if (inner != LogLevel::Unknown && is_ascii_alpha(tok.front())) {
                    out.level = inner;
                    break;
                }
            }
        }
    }

    out.tokens.reserve(raw_tokens.size() - msg_start);
    for (std::size_t i = msg_start; i < raw_tokens.size(); ++i) {
        std::string_view tok = raw_tokens[i];

        if (!out.latency_ms.has_value()) {
            std::string_view clean = tok;
            while (!clean.empty() && (clean.back() == ',' || clean.back() == ';' || clean.back() == ')')) {
                clean.remove_suffix(1);
            }
            auto eq = clean.find('=');
            if (eq != std::string_view::npos && eq > 0 && eq + 1 < clean.size()) {
                std::string_view key = clean.substr(0, eq);
                std::string_view val = clean.substr(eq + 1);
                if (is_latency_key(key)) {
                    if (auto ms = parse_duration_ms(val)) {
                        out.latency_ms = ms;
                    } else if (to_lower_ascii(key).ends_with("_ms")) {
                        std::size_t end_p = 0;
                        double v = 0.0;
                        if (parse_number_prefix(val, end_p, v) && end_p == val.size() && v >= 0.0) {
                            out.latency_ms = v;
                        }
                    }
                }
            } else if (i > msg_start) {
                std::string prev = to_lower_ascii(raw_tokens[i - 1]);
                if (!prev.empty() && prev.back() == ':') {
                    prev.pop_back();
                }
                if (is_latency_key(prev)) {
                    if (auto ms = parse_duration_ms(clean)) {
                        out.latency_ms = ms;
                    }
                }
            }
        }

        out.tokens.push_back(mask_token(tok));
    }

    std::ostringstream oss;
    for (std::size_t i = 0; i < out.tokens.size(); ++i) {
        if (i > 0) {
            oss << ' ';
        }
        oss << out.tokens[i];
    }
    out.masked_message = oss.str();

    return out;
}

std::string json_escape(std::string_view input) {
    std::string out;
    out.reserve(input.size() + 8);
    for (unsigned char c : input) {
        switch (c) {
            case '"': out.append("\\\""); break;
            case '\\': out.append("\\\\"); break;
            case '\b': out.append("\\b"); break;
            case '\f': out.append("\\f"); break;
            case '\n': out.append("\\n"); break;
            case '\r': out.append("\\r"); break;
            case '\t': out.append("\\t"); break;
            default:
                if (c < 0x20) {
                    char buf[7];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out.append(buf);
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    return out;
}

}  // namespace logdrain
