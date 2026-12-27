#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <string>
#include <string_view>

#include "logdrain/anomaly.hpp"
#include "logdrain/drain.hpp"
#include "logdrain/parser.hpp"

namespace {

struct CliOptions {
    std::string input_path;
    bool json_output = false;
    std::size_t top_n = 10;
    logdrain::DrainConfig drain;
    logdrain::AnomalyConfig anomaly;
    logdrain::ParserConfig parser;
};

bool parse_size_arg(const char* value, std::size_t& out) {
    if (!value || *value == '\0' || *value == '-') {
        return false;
    }
    char* end = nullptr;
    unsigned long long parsed = std::strtoull(value, &end, 10);
    if (end == value || *end != '\0') {
        return false;
    }
    out = static_cast<std::size_t>(parsed);
    return true;
}

bool parse_double_arg(const char* value, double& out) {
    if (!value || *value == '\0') {
        return false;
    }
    char* end = nullptr;
    double parsed = std::strtod(value, &end);
    if (end == value || *end != '\0' || !std::isfinite(parsed)) {
        return false;
    }
    out = parsed;
    return true;
}

void print_usage(std::ostream& out) {
    out << "Usage: logdrain [options] [file]\n"
        << "Options:\n"
        << "  --file <path>                 Read logs from file (default: stdin)\n"
        << "  --json                        Emit structured JSON report\n"
        << "  --top <N>                     Number of top templates (default: 10)\n"
        << "  --depth <N>                   Drain tree depth (default: 4)\n"
        << "  --st <float>                  Similarity threshold [0,1] (default: 0.5)\n"
        << "  --max-children <N>            Max children per tree node (default: 100)\n"
        << "  --max-clusters <N>            Max template clusters (default: 10000)\n"
        << "  --window <N>                  Lines per error-rate window (default: 100)\n"
        << "  --z-threshold <float>         EWMA Z-score threshold (default: 3.0)\n"
        << "  --ewma-alpha <float>          EWMA smoothing factor (0,1] (default: 0.2)\n"
        << "  --warmup-windows <N>          Error-rate warmup windows (default: 5)\n"
        << "  --new-template-warmup <N>     Lines before flagging new templates (default: 50)\n"
        << "  --max-line-length <N>         Truncation limit per line (default: 16384)\n"
        << "  -h, --help                    Show this help message\n";
}

bool parse_args(int argc, char* argv[], CliOptions& opts, bool& show_help) {
    show_help = false;
    for (int i = 1; i < argc; ++i) {
        std::string_view arg(argv[i]);
        auto next_val = [&]() -> const char* {
            if (i + 1 >= argc) {
                return nullptr;
            }
            return argv[++i];
        };

        if (arg == "-h" || arg == "--help") {
            show_help = true;
            return true;
        } else if (arg == "--json") {
            opts.json_output = true;
        } else if (arg == "--file") {
            const char* v = next_val();
            if (!v) return false;
            opts.input_path = v;
        } else if (arg == "--top") {
            if (!parse_size_arg(next_val(), opts.top_n)) return false;
        } else if (arg == "--depth") {
            if (!parse_size_arg(next_val(), opts.drain.depth) || opts.drain.depth < 2) return false;
        } else if (arg == "--st") {
            if (!parse_double_arg(next_val(), opts.drain.similarity_threshold) ||
                opts.drain.similarity_threshold < 0.0 || opts.drain.similarity_threshold > 1.0) {
                return false;
            }
        } else if (arg == "--max-children") {
            if (!parse_size_arg(next_val(), opts.drain.max_children) || opts.drain.max_children == 0) return false;
        } else if (arg == "--max-clusters") {
            if (!parse_size_arg(next_val(), opts.drain.max_clusters) || opts.drain.max_clusters == 0) return false;
        } else if (arg == "--window") {
            if (!parse_size_arg(next_val(), opts.anomaly.window_size) || opts.anomaly.window_size == 0) return false;
        } else if (arg == "--z-threshold") {
            if (!parse_double_arg(next_val(), opts.anomaly.z_threshold) || opts.anomaly.z_threshold <= 0.0) return false;
        } else if (arg == "--ewma-alpha") {
            if (!parse_double_arg(next_val(), opts.anomaly.ewma_alpha) ||
                opts.anomaly.ewma_alpha <= 0.0 || opts.anomaly.ewma_alpha > 1.0) {
                return false;
            }
        } else if (arg == "--warmup-windows") {
            if (!parse_size_arg(next_val(), opts.anomaly.min_warmup_windows)) return false;
        } else if (arg == "--new-template-warmup") {
            if (!parse_size_arg(next_val(), opts.anomaly.new_template_warmup)) return false;
        } else if (arg == "--max-line-length") {
            if (!parse_size_arg(next_val(), opts.parser.max_line_length) || opts.parser.max_line_length < 16) return false;
        } else if (!arg.empty() && arg[0] == '-' && arg != "-") {
            return false;
        } else if (opts.input_path.empty()) {
            opts.input_path = std::string(arg);
        } else {
            return false;
        }
    }
    return true;
}

void write_stats_json(std::ostream& out, const logdrain::WelfordStats& stats) {
    out << "{\"count\":" << stats.count()
        << ",\"mean\":" << stats.mean()
        << ",\"stddev\":" << stats.sample_stddev()
        << ",\"min\":" << stats.min()
        << ",\"max\":" << stats.max() << "}";
}

void emit_json(std::ostream& out,
               const logdrain::DrainTree& tree,
               const logdrain::AnomalyDetector& detector,
               std::size_t top_n,
               std::size_t empty_lines,
               std::size_t truncated_lines) {
    auto top = tree.top_clusters(top_n);
    const auto& incidents = detector.incidents();

    out << std::setprecision(6);
    out << "{\n"
        << "  \"summary\": {\n"
        << "    \"total_lines\": " << detector.total_lines() << ",\n"
        << "    \"empty_lines\": " << empty_lines << ",\n"
        << "    \"truncated_lines\": " << truncated_lines << ",\n"
        << "    \"total_errors\": " << detector.total_errors() << ",\n"
        << "    \"unique_templates\": " << tree.cluster_count() << ",\n"
        << "    \"windows\": " << detector.window_count() << ",\n"
        << "    \"incident_count\": " << incidents.size() << "\n"
        << "  },\n"
        << "  \"error_rate_stats\": ";
    write_stats_json(out, detector.error_rate_stats());
    out << ",\n  \"latency_stats\": ";
    write_stats_json(out, detector.latency_stats());
    out << ",\n  \"top_templates\": [\n";
    for (std::size_t i = 0; i < top.size(); ++i) {
        const auto& c = top[i];
        out << "    {\"id\":" << c.id
            << ",\"count\":" << c.count
            << ",\"error_count\":" << c.error_count
            << ",\"first_line\":" << c.first_seen_line
            << ",\"last_line\":" << c.last_seen_line
            << ",\"template\":\"" << logdrain::json_escape(c.template_str()) << "\"}";
        if (i + 1 < top.size()) out << ',';
        out << '\n';
    }
    out << "  ],\n  \"incidents\": [\n";
    for (std::size_t i = 0; i < incidents.size(); ++i) {
        const auto& inc = incidents[i];
        out << "    {\"type\":\"" << logdrain::incident_type_to_string(inc.type)
            << "\",\"line\":" << inc.line_number
            << ",\"window\":" << inc.window_index
            << ",\"cluster_id\":" << inc.cluster_id
            << ",\"value\":" << inc.value
            << ",\"baseline_mean\":" << inc.baseline_mean
            << ",\"baseline_std\":" << inc.baseline_std
            << ",\"z_score\":" << inc.z_score
            << ",\"detail\":\"" << logdrain::json_escape(inc.detail) << "\"}";
        if (i + 1 < incidents.size()) out << ',';
        out << '\n';
    }
    out << "  ]\n}\n";
}

void emit_text(std::ostream& out,
               const logdrain::DrainTree& tree,
               const logdrain::AnomalyDetector& detector,
               std::size_t top_n,
               std::size_t empty_lines,
               std::size_t truncated_lines) {
    out << std::fixed << std::setprecision(4);
    out << "Summary\n"
        << "  lines: " << detector.total_lines()
        << " (empty=" << empty_lines << ", truncated=" << truncated_lines << ")\n"
        << "  errors: " << detector.total_errors()
        << " | templates: " << tree.cluster_count()
        << " | windows: " << detector.window_count()
        << " | incidents: " << detector.incidents().size() << "\n";

    if (detector.error_rate_stats().count() > 0) {
        const auto& s = detector.error_rate_stats();
        out << "  error_rate: mean=" << s.mean()
            << " std=" << s.sample_stddev()
            << " max=" << s.max() << "\n";
    }
    if (detector.latency_stats().count() > 0) {
        const auto& s = detector.latency_stats();
        out << std::setprecision(2)
            << "  latency_ms: mean=" << s.mean()
            << " std=" << s.sample_stddev()
            << " min=" << s.min()
            << " max=" << s.max() << "\n";
    }

    out << "\nTop Templates\n";
    for (const auto& c : tree.top_clusters(top_n)) {
        out << "  [" << c.count << "] (#" << c.id << ") " << c.template_str() << "\n";
    }

    out << "\nIncidents\n";
    if (detector.incidents().empty()) {
        out << "  none\n";
    } else {
        for (const auto& inc : detector.incidents()) {
            out << "  line=" << inc.line_number
                << " win=" << inc.window_index
                << " type=" << logdrain::incident_type_to_string(inc.type)
                << " " << inc.detail << "\n";
        }
    }
}

}  // namespace

int main(int argc, char* argv[]) {
    CliOptions opts;
    bool show_help = false;
    if (!parse_args(argc, argv, opts, show_help)) {
        std::cerr << "Invalid arguments. Use --help for usage.\n";
        return 1;
    }
    if (show_help) {
        print_usage(std::cout);
        return 0;
    }

    std::ifstream file_stream;
    std::istream* input = &std::cin;
    if (!opts.input_path.empty() && opts.input_path != "-") {
        file_stream.open(opts.input_path);
        if (!file_stream.is_open()) {
            std::cerr << "Failed to open input file: " << opts.input_path << "\n";
            return 1;
        }
        input = &file_stream;
    }

    logdrain::DrainTree tree(opts.drain);
    logdrain::AnomalyDetector detector(opts.anomaly);

    std::string line;
    std::size_t line_number = 0;
    std::size_t empty_lines = 0;
    std::size_t truncated_lines = 0;

    while (std::getline(*input, line)) {
        ++line_number;
        auto parsed = logdrain::parse_line(line, opts.parser);
        if (!parsed.has_value()) {
            ++empty_lines;
            continue;
        }
        if (parsed->truncated) {
            ++truncated_lines;
        }
        auto drain_res = tree.add_log(parsed->tokens, line_number, parsed->is_error());
        detector.observe(*parsed, drain_res, line_number);
    }

    detector.flush_window();

    if (opts.json_output) {
        emit_json(std::cout, tree, detector, opts.top_n, empty_lines, truncated_lines);
    } else {
        emit_text(std::cout, tree, detector, opts.top_n, empty_lines, truncated_lines);
    }

    return 0;
}
