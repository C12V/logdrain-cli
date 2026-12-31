#pragma once

#include <cstddef>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include "logdrain/drain.hpp"
#include "logdrain/parser.hpp"

namespace logdrain {

class WelfordStats {
public:
    void update(double value) noexcept;

    std::size_t count() const noexcept { return count_; }
    double mean() const noexcept { return mean_; }
    double variance() const noexcept;
    double sample_variance() const noexcept;
    double stddev() const noexcept;
    double sample_stddev() const noexcept;
    double min() const noexcept { return count_ == 0 ? 0.0 : min_; }
    double max() const noexcept { return count_ == 0 ? 0.0 : max_; }

private:
    std::size_t count_ = 0;
    double mean_ = 0.0;
    double m2_ = 0.0;
    double min_ = std::numeric_limits<double>::infinity();
    double max_ = -std::numeric_limits<double>::infinity();
};

class EwmaTracker {
public:
    explicit EwmaTracker(double alpha = 0.2, double min_stddev = 1e-6) noexcept;

    double update_and_score(double value) noexcept;

    std::size_t count() const noexcept { return count_; }
    double mean() const noexcept { return mean_; }
    double stddev() const noexcept;

private:
    double alpha_;
    double min_stddev_;
    std::size_t count_ = 0;
    double mean_ = 0.0;
    double variance_ = 0.0;
};

enum class IncidentType {
    ErrorRateSpike,
    LatencyOutlier,
    NewTemplate,
};

std::string_view incident_type_to_string(IncidentType type) noexcept;

struct Incident {
    IncidentType type = IncidentType::NewTemplate;
    std::size_t line_number = 0;
    std::size_t window_index = 0;
    double value = 0.0;
    double baseline_mean = 0.0;
    double baseline_std = 0.0;
    double z_score = 0.0;
    std::size_t cluster_id = 0;
    std::string detail;
};

struct AnomalyConfig {
    std::size_t window_size = 100;
    double ewma_alpha = 0.2;
    double z_threshold = 3.0;
    std::size_t min_warmup_windows = 5;
    std::size_t min_warmup_latency = 10;
    std::size_t new_template_warmup = 50;
    double latency_min_stddev_ms = 1.0;
    double error_rate_min_stddev = 0.01;
};

class AnomalyDetector {
public:
    explicit AnomalyDetector(AnomalyConfig config = {});

    std::vector<Incident> observe(const ParsedLog& log,
                                  const DrainResult& drain_result,
                                  std::size_t line_number);

    std::vector<Incident> observe_error_rate_window(double error_rate,
                                                    std::size_t window_index,
                                                    std::size_t line_number);

    std::vector<Incident> flush_window();

    const WelfordStats& error_rate_stats() const noexcept { return error_rate_stats_; }
    const WelfordStats& latency_stats() const noexcept { return latency_stats_; }
    const std::vector<Incident>& incidents() const noexcept { return incidents_; }
    std::size_t total_lines() const noexcept { return total_lines_; }
    std::size_t total_errors() const noexcept { return total_errors_; }
    std::size_t window_count() const noexcept { return window_index_; }
    const AnomalyConfig& config() const noexcept { return config_; }

private:
    AnomalyConfig config_;
    WelfordStats error_rate_stats_;
    WelfordStats latency_stats_;
    EwmaTracker error_ewma_;
    EwmaTracker latency_ewma_;
    std::vector<Incident> incidents_;
    std::size_t total_lines_ = 0;
    std::size_t total_errors_ = 0;
    std::size_t window_lines_ = 0;
    std::size_t window_errors_ = 0;
    std::size_t window_index_ = 0;
    std::size_t last_line_number_ = 0;
};

}
