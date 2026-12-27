#include "logdrain/anomaly.hpp"

#include <algorithm>
#include <cmath>
#include <sstream>

namespace logdrain {

void WelfordStats::update(double value) noexcept {
    if (!std::isfinite(value)) {
        return;
    }
    ++count_;
    if (value < min_) min_ = value;
    if (value > max_) max_ = value;
    double delta = value - mean_;
    mean_ += delta / static_cast<double>(count_);
    double delta2 = value - mean_;
    m2_ += delta * delta2;
}

double WelfordStats::variance() const noexcept {
    if (count_ == 0) {
        return 0.0;
    }
    return m2_ / static_cast<double>(count_);
}

double WelfordStats::sample_variance() const noexcept {
    if (count_ < 2) {
        return 0.0;
    }
    return m2_ / static_cast<double>(count_ - 1);
}

double WelfordStats::stddev() const noexcept {
    return std::sqrt(std::max(0.0, variance()));
}

double WelfordStats::sample_stddev() const noexcept {
    return std::sqrt(std::max(0.0, sample_variance()));
}

EwmaTracker::EwmaTracker(double alpha, double min_stddev) noexcept
    : alpha_(std::clamp(alpha, 1e-4, 1.0)),
      min_stddev_(std::max(min_stddev, 1e-9)) {}

double EwmaTracker::update_and_score(double value) noexcept {
    if (!std::isfinite(value)) {
        return 0.0;
    }
    if (count_ == 0) {
        mean_ = value;
        variance_ = 0.0;
        count_ = 1;
        return 0.0;
    }

    // Score against prior baseline so an isolated spike cannot dilute its own z-score.
    double scale = std::max(std::sqrt(std::max(0.0, variance_)), min_stddev_);
    double z = (value - mean_) / scale;

    double diff = value - mean_;
    double incr = alpha_ * diff;
    mean_ += incr;
    variance_ = (1.0 - alpha_) * (variance_ + diff * incr);
    ++count_;

    return z;
}

double EwmaTracker::stddev() const noexcept {
    return std::sqrt(std::max(0.0, variance_));
}

std::string_view incident_type_to_string(IncidentType type) noexcept {
    switch (type) {
        case IncidentType::ErrorRateSpike: return "error_rate_spike";
        case IncidentType::LatencyOutlier: return "latency_outlier";
        case IncidentType::NewTemplate: return "new_template";
    }
    return "unknown";
}

AnomalyDetector::AnomalyDetector(AnomalyConfig config)
    : config_(config),
      error_ewma_(config.ewma_alpha, config.error_rate_min_stddev),
      latency_ewma_(config.ewma_alpha, config.latency_min_stddev_ms) {
    if (config_.window_size == 0) {
        config_.window_size = 1;
    }
}

std::vector<Incident> AnomalyDetector::observe_error_rate_window(double error_rate,
                                                                 std::size_t window_index,
                                                                 std::size_t line_number) {
    std::vector<Incident> emitted;
    double prev_mean = error_ewma_.mean();
    double prev_std = std::max(error_ewma_.stddev(), config_.error_rate_min_stddev);
    std::size_t seen = error_ewma_.count();

    double z = error_ewma_.update_and_score(error_rate);
    error_rate_stats_.update(error_rate);

    if (seen >= config_.min_warmup_windows && z > config_.z_threshold) {
        std::ostringstream detail;
        detail.precision(4);
        detail << "error_rate=" << error_rate
               << " baseline_mean=" << prev_mean
               << " z=" << z;
        Incident inc;
        inc.type = IncidentType::ErrorRateSpike;
        inc.line_number = line_number;
        inc.window_index = window_index;
        inc.value = error_rate;
        inc.baseline_mean = prev_mean;
        inc.baseline_std = prev_std;
        inc.z_score = z;
        inc.detail = detail.str();
        incidents_.push_back(inc);
        emitted.push_back(std::move(inc));
    }

    return emitted;
}

std::vector<Incident> AnomalyDetector::observe(const ParsedLog& log,
                                               const DrainResult& drain_result,
                                               std::size_t line_number) {
    std::vector<Incident> emitted;
    ++total_lines_;
    ++window_lines_;
    last_line_number_ = line_number;

    if (log.is_error()) {
        ++total_errors_;
        ++window_errors_;
    }

    if (drain_result.is_new && total_lines_ > config_.new_template_warmup) {
        Incident inc;
        inc.type = IncidentType::NewTemplate;
        inc.line_number = line_number;
        inc.window_index = window_index_;
        inc.cluster_id = drain_result.cluster_id;
        inc.detail = drain_result.template_str;
        incidents_.push_back(inc);
        emitted.push_back(std::move(inc));
    }

    if (log.latency_ms.has_value()) {
        double lat = *log.latency_ms;
        double prev_mean = latency_ewma_.mean();
        double prev_std = std::max(latency_ewma_.stddev(), config_.latency_min_stddev_ms);
        std::size_t seen = latency_ewma_.count();

        double z = latency_ewma_.update_and_score(lat);
        latency_stats_.update(lat);

        if (seen >= config_.min_warmup_latency && z > config_.z_threshold) {
            std::ostringstream detail;
            detail.precision(2);
            detail << std::fixed << "latency_ms=" << lat
                   << " baseline_mean=" << prev_mean
                   << " z=" << z;
            Incident inc;
            inc.type = IncidentType::LatencyOutlier;
            inc.line_number = line_number;
            inc.window_index = window_index_;
            inc.value = lat;
            inc.baseline_mean = prev_mean;
            inc.baseline_std = prev_std;
            inc.z_score = z;
            inc.cluster_id = drain_result.cluster_id;
            inc.detail = detail.str();
            incidents_.push_back(inc);
            emitted.push_back(std::move(inc));
        }
    }

    if (window_lines_ >= config_.window_size) {
        double rate = static_cast<double>(window_errors_) / static_cast<double>(window_lines_);
        auto win_inc = observe_error_rate_window(rate, window_index_, line_number);
        emitted.insert(emitted.end(), win_inc.begin(), win_inc.end());
        ++window_index_;
        window_lines_ = 0;
        window_errors_ = 0;
    }

    return emitted;
}

std::vector<Incident> AnomalyDetector::flush_window() {
    if (window_lines_ == 0) {
        return {};
    }
    double rate = static_cast<double>(window_errors_) / static_cast<double>(window_lines_);
    auto emitted = observe_error_rate_window(rate, window_index_, last_line_number_);
    ++window_index_;
    window_lines_ = 0;
    window_errors_ = 0;
    return emitted;
}

}  // namespace logdrain
