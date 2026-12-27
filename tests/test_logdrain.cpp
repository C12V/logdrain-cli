#include <cmath>
#include <cstdio>
#include <functional>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "logdrain/anomaly.hpp"
#include "logdrain/drain.hpp"
#include "logdrain/parser.hpp"

namespace {

int g_failed = 0;

void check(bool cond, const char* expr, int line) {
    if (!cond) {
        std::cerr << "  assertion failed at line " << line << ": " << expr << "\n";
        ++g_failed;
    }
}

#define CHECK(expr) check((expr), #expr, __LINE__)

struct TestCase {
    const char* name;
    std::function<void()> fn;
};

std::string run_cli_json(const std::string& input_text) {
    std::string cmd = "./build/logdrain --json --window 10 --warmup-windows 3 --new-template-warmup 5";
    FILE* pipe_in = popen("mktemp", "r");
    if (!pipe_in) return {};
    char path_buf[256] = {};
    if (!std::fgets(path_buf, sizeof(path_buf), pipe_in)) {
        pclose(pipe_in);
        return {};
    }
    pclose(pipe_in);
    std::string tmp_path(path_buf);
    while (!tmp_path.empty() && (tmp_path.back() == '\n' || tmp_path.back() == '\r')) {
        tmp_path.pop_back();
    }

    FILE* f = std::fopen(tmp_path.c_str(), "wb");
    if (!f) return {};
    std::fwrite(input_text.data(), 1, input_text.size(), f);
    std::fclose(f);

    std::string full_cmd = cmd + " --file " + tmp_path;
    FILE* out = popen(full_cmd.c_str(), "r");
    std::string result;
    if (out) {
        char buf[1024];
        while (std::fgets(buf, sizeof(buf), out)) {
            result.append(buf);
        }
        pclose(out);
    }
    std::remove(tmp_path.c_str());
    return result;
}

void test_mask_ipv4_and_port() {
    CHECK(logdrain::mask_token("192.168.1.42") == "<IP>");
    CHECK(logdrain::mask_token("10.0.0.1:8080") == "<IP>");
    CHECK(logdrain::mask_token("(127.0.0.1),") == "(<IP>),");
    CHECK(logdrain::mask_token("999.1.1.1") != "<IP>");
}

void test_mask_ipv6() {
    CHECK(logdrain::mask_token("2001:db8::1") == "<IP>");
    CHECK(logdrain::mask_token("fe80::1ff:fe23:4567:890a") == "<IP>");
    CHECK(logdrain::mask_token("[::1]:443") == "<IP>");
    CHECK(logdrain::mask_token("::1") == "<IP>");
}

void test_mask_uuid() {
    CHECK(logdrain::mask_token("550e8400-e29b-41d4-a716-446655440000") == "<UUID>");
    CHECK(logdrain::mask_token("req=550e8400-e29b-41d4-a716-446655440000") == "req=<UUID>");
    CHECK(logdrain::mask_token("550e8400-e29b-41d4-a716-44665544000g") != "<UUID>");
}

void test_mask_hex_and_numbers() {
    CHECK(logdrain::mask_token("0xdeadbeef") == "<HEX>");
    CHECK(logdrain::mask_token("a1b2c3d4e5f6") == "<HEX>");
    CHECK(logdrain::mask_token("42") == "<NUM>");
    CHECK(logdrain::mask_token("-3.14") == "<NUM>");
    CHECK(logdrain::mask_token("125ms") == "<NUM>ms");
}

void test_parse_key_value_and_path() {
    auto parsed = logdrain::parse_line(
        "2026-12-27T04:12:00Z INFO GET /users/48291 client=10.2.3.4 trace=deadbeefcafe status=200");
    CHECK(parsed.has_value());
    CHECK(parsed->timestamp == "2026-12-27T04:12:00Z");
    CHECK(parsed->level == logdrain::LogLevel::Info);
    CHECK(parsed->masked_message == "GET /users/<NUM> client=<IP> trace=<HEX> status=<NUM>");
}

void test_parse_empty_and_whitespace() {
    CHECK(!logdrain::parse_line("").has_value());
    CHECK(!logdrain::parse_line("   \t\r\n  ").has_value());
}

void test_parse_long_line_truncates() {
    logdrain::ParserConfig cfg;
    cfg.max_line_length = 64;
    cfg.max_tokens = 128;
    std::string long_line = "INFO request failed " + std::string(500, 'x');
    auto parsed = logdrain::parse_line(long_line, cfg);
    CHECK(parsed.has_value());
    CHECK(parsed->truncated);
    CHECK(parsed->raw_line.size() == 64);
}

void test_parse_log_without_timestamp() {
    auto parsed = logdrain::parse_line("ERROR connection refused to 10.1.2.3:5432 retry=3");
    CHECK(parsed.has_value());
    CHECK(parsed->timestamp.empty());
    CHECK(parsed->level == logdrain::LogLevel::Error);
    CHECK(parsed->is_error());
    CHECK(parsed->masked_message == "connection refused to <IP> retry=<NUM>");
}

void test_parse_latency_units() {
    auto p_ms = logdrain::parse_line("2026-12-27T04:00:00Z INFO handled latency=42.5ms");
    auto p_s = logdrain::parse_line("2026-12-27T04:00:01Z INFO handled duration=1.5s");
    auto p_us = logdrain::parse_line("2026-12-27T04:00:02Z INFO handled elapsed=500us");
    CHECK(p_ms.has_value() && p_ms->latency_ms.has_value());
    CHECK(std::fabs(*p_ms->latency_ms - 42.5) < 1e-6);
    CHECK(p_s.has_value() && p_s->latency_ms.has_value());
    CHECK(std::fabs(*p_s->latency_ms - 1500.0) < 1e-6);
    CHECK(p_us.has_value() && p_us->latency_ms.has_value());
    CHECK(std::fabs(*p_us->latency_ms - 0.5) < 1e-6);
}

void test_drain_groups_1000_varied_lines() {
    logdrain::DrainTree tree({.depth = 4, .similarity_threshold = 0.5, .max_children = 50});
    for (int i = 0; i < 1000; ++i) {
        std::ostringstream oss;
        oss << "2026-12-27T04:00:00Z INFO Accepted connection from 10."
            << (i % 250) << "." << ((i / 250) % 250) << "." << ((i % 200) + 1)
            << ":" << (1024 + (i % 50000))
            << " req=550e8400-e29b-41d4-a716-" << std::hex << (0x446655440000ULL + i)
            << " latency=" << std::dec << (10 + (i % 40)) << "ms";
        auto parsed = logdrain::parse_line(oss.str());
        CHECK(parsed.has_value());
        tree.add_log(parsed->tokens, static_cast<std::size_t>(i + 1), parsed->is_error());
    }
    CHECK(tree.cluster_count() == 1);
    auto top = tree.top_clusters(5);
    CHECK(top.size() == 1);
    CHECK(top[0].count == 1000);
}

void test_drain_separates_distinct_templates() {
    logdrain::DrainTree tree({.depth = 4, .similarity_threshold = 0.5, .max_children = 50});
    auto a1 = logdrain::parse_line("INFO User login succeeded user=100 from 10.0.0.1");
    auto a2 = logdrain::parse_line("INFO User login succeeded user=200 from 10.0.0.2");
    auto b1 = logdrain::parse_line("ERROR Disk write failed device=sda1 code=5");
    auto c1 = logdrain::parse_line("WARN Cache eviction triggered keys=512 pool=main");

    tree.add_log(a1->tokens, 1, false);
    tree.add_log(a2->tokens, 2, false);
    tree.add_log(b1->tokens, 3, true);
    tree.add_log(c1->tokens, 4, false);

    CHECK(tree.cluster_count() == 3);
    auto top = tree.top_clusters(3);
    CHECK(top[0].count == 2);
    CHECK(top[1].count == 1);
    CHECK(top[2].count == 1);
}

void test_drain_promotes_divergent_token_to_wildcard() {
    logdrain::DrainTree tree({.depth = 4, .similarity_threshold = 0.5, .max_children = 50});
    auto l1 = logdrain::parse_line("INFO Service started alpha on node west");
    auto l2 = logdrain::parse_line("INFO Service started beta on node east");
    auto r1 = tree.add_log(l1->tokens, 1, false);
    auto r2 = tree.add_log(l2->tokens, 2, false);

    CHECK(r1.is_new);
    CHECK(!r2.is_new);
    CHECK(r1.cluster_id == r2.cluster_id);
    CHECK(r2.template_str == "Service started <*> on node <*>");
}

void test_drain_max_children_caps_cardinality() {
    logdrain::DrainTree tree({.depth = 4, .similarity_threshold = 0.5, .max_children = 3, .max_clusters = 500});
    for (int i = 0; i < 40; ++i) {
        std::string tok = "svc_" + std::string(1, static_cast<char>('a' + (i % 26))) +
                          std::string(1, static_cast<char>('a' + (i / 26)));
        std::vector<std::string> tokens = {tok, "restarted", "cleanly", "now"};
        tree.add_log(tokens, static_cast<std::size_t>(i + 1), false);
    }
    // Distinct length-4 messages share the same prefix slot after max_children saturates.
    CHECK(tree.cluster_count() < 40);
    CHECK(tree.cluster_count() <= 4);
}

void test_drain_max_clusters_bounds_memory() {
    logdrain::DrainTree tree({.depth = 4, .similarity_threshold = 0.9, .max_children = 10, .max_clusters = 5});
    for (int i = 0; i < 30; ++i) {
        std::vector<std::string> tokens;
        for (int j = 0; j < (i % 7) + 2; ++j) {
            tokens.push_back("tok_" + std::to_string(i * 100 + j));
        }
        tree.add_log(tokens, static_cast<std::size_t>(i + 1), false);
    }
    CHECK(tree.cluster_count() == 5);
}

void test_welford_numerical_stability() {
    logdrain::WelfordStats stats;
    constexpr double kOffset = 1e9;
    const double vals[] = {kOffset + 4.0, kOffset + 7.0, kOffset + 13.0, kOffset + 16.0};
    for (double v : vals) {
        stats.update(v);
    }
    CHECK(stats.count() == 4);
    CHECK(std::fabs(stats.mean() - (kOffset + 10.0)) < 1e-6);
    CHECK(std::fabs(stats.sample_variance() - 30.0) < 1e-6);
    CHECK(std::fabs(stats.variance() - 22.5) < 1e-6);
    CHECK(std::fabs(stats.min() - (kOffset + 4.0)) < 1e-6);
    CHECK(std::fabs(stats.max() - (kOffset + 16.0)) < 1e-6);
}

void test_ewma_spike_without_false_positives() {
    logdrain::AnomalyConfig cfg;
    cfg.ewma_alpha = 0.2;
    cfg.z_threshold = 3.0;
    cfg.min_warmup_windows = 5;
    cfg.error_rate_min_stddev = 0.01;
    logdrain::AnomalyDetector detector(cfg);

    const double normal[] = {0.01, 0.02, 0.015, 0.018, 0.012, 0.02, 0.014, 0.016, 0.013, 0.019, 0.015};
    for (std::size_t i = 0; i < 11; ++i) {
        auto inc = detector.observe_error_rate_window(normal[i], i, (i + 1) * 100);
        CHECK(inc.empty());
    }

    auto spike = detector.observe_error_rate_window(0.28, 11, 1200);
    CHECK(spike.size() == 1);
    CHECK(spike[0].type == logdrain::IncidentType::ErrorRateSpike);
    CHECK(spike[0].z_score > 3.0);
}

void test_anomaly_detects_latency_outlier() {
    logdrain::AnomalyConfig cfg;
    cfg.ewma_alpha = 0.2;
    cfg.z_threshold = 3.0;
    cfg.min_warmup_latency = 8;
    cfg.new_template_warmup = 100;
    cfg.latency_min_stddev_ms = 2.0;
    logdrain::AnomalyDetector detector(cfg);
    logdrain::DrainTree tree;

    for (int i = 0; i < 12; ++i) {
        std::string line = "INFO req ok latency=" + std::to_string(20 + (i % 4)) + "ms";
        auto p = logdrain::parse_line(line);
        auto r = tree.add_log(p->tokens, static_cast<std::size_t>(i + 1), false);
        auto inc = detector.observe(*p, r, static_cast<std::size_t>(i + 1));
        CHECK(inc.empty());
    }

    auto slow = logdrain::parse_line("INFO req ok latency=250ms");
    auto r = tree.add_log(slow->tokens, 13, false);
    auto inc = detector.observe(*slow, r, 13);
    CHECK(inc.size() == 1);
    CHECK(inc[0].type == logdrain::IncidentType::LatencyOutlier);
    CHECK(inc[0].z_score > 3.0);
}

void test_anomaly_alerts_new_template_after_warmup() {
    logdrain::AnomalyConfig cfg;
    cfg.new_template_warmup = 5;
    cfg.window_size = 100;
    logdrain::AnomalyDetector detector(cfg);
    logdrain::DrainTree tree;

    for (int i = 0; i < 6; ++i) {
        auto p = logdrain::parse_line("INFO heartbeat ok seq=" + std::to_string(i));
        auto r = tree.add_log(p->tokens, static_cast<std::size_t>(i + 1), false);
        auto inc = detector.observe(*p, r, static_cast<std::size_t>(i + 1));
        CHECK(inc.empty());
    }

    auto novel = logdrain::parse_line("ERROR unexpected kernel panic code=77");
    auto r = tree.add_log(novel->tokens, 7, true);
    auto inc = detector.observe(*novel, r, 7);
    CHECK(inc.size() == 1);
    CHECK(inc[0].type == logdrain::IncidentType::NewTemplate);
}

void test_json_escape_and_cli_output() {
    CHECK(logdrain::json_escape("a\"b\\c\n\t") == "a\\\"b\\\\c\\n\\t");

    std::ostringstream sample;
    for (int i = 0; i < 35; ++i) {
        sample << "2026-12-27T04:00:00Z INFO ok user=" << i << " latency=" << (10 + (i % 3)) << "ms\n";
    }
    sample << "2026-12-27T04:01:00Z ERROR boom \"quoted\" latency=999ms\n";
    sample << "   \n";
    for (int i = 0; i < 9; ++i) {
        sample << "2026-12-27T04:01:01Z ERROR boom \"quoted\" latency=12ms\n";
    }

    std::string json = run_cli_json(sample.str());
    CHECK(!json.empty());
    CHECK(json.find("\"summary\"") != std::string::npos);
    CHECK(json.find("\"top_templates\"") != std::string::npos);
    CHECK(json.find("\"incidents\"") != std::string::npos);
    CHECK(json.find("\"error_rate_spike\"") != std::string::npos);
    CHECK(json.find("\\\"quoted\\\"") != std::string::npos);
    CHECK(json.find("\"empty_lines\": 1") != std::string::npos);
}

}  // namespace

int main() {
    const std::vector<TestCase> tests = {
        {"mask_ipv4_and_port", test_mask_ipv4_and_port},
        {"mask_ipv6", test_mask_ipv6},
        {"mask_uuid", test_mask_uuid},
        {"mask_hex_and_numbers", test_mask_hex_and_numbers},
        {"parse_key_value_and_path", test_parse_key_value_and_path},
        {"parse_empty_and_whitespace", test_parse_empty_and_whitespace},
        {"parse_long_line_truncates", test_parse_long_line_truncates},
        {"parse_log_without_timestamp", test_parse_log_without_timestamp},
        {"parse_latency_units", test_parse_latency_units},
        {"drain_groups_1000_varied_lines", test_drain_groups_1000_varied_lines},
        {"drain_separates_distinct_templates", test_drain_separates_distinct_templates},
        {"drain_promotes_divergent_token_to_wildcard", test_drain_promotes_divergent_token_to_wildcard},
        {"drain_max_children_caps_cardinality", test_drain_max_children_caps_cardinality},
        {"drain_max_clusters_bounds_memory", test_drain_max_clusters_bounds_memory},
        {"welford_numerical_stability", test_welford_numerical_stability},
        {"ewma_spike_without_false_positives", test_ewma_spike_without_false_positives},
        {"anomaly_detects_latency_outlier", test_anomaly_detects_latency_outlier},
        {"anomaly_alerts_new_template_after_warmup", test_anomaly_alerts_new_template_after_warmup},
        {"json_escape_and_cli_output", test_json_escape_and_cli_output},
    };

    int passed = 0;
    for (const auto& t : tests) {
        int before = g_failed;
        t.fn();
        if (g_failed == before) {
            std::cout << "[PASS] " << t.name << "\n";
            ++passed;
        } else {
            std::cout << "[FAIL] " << t.name << "\n";
        }
    }

    std::cout << "\n" << passed << "/" << tests.size() << " tests passed.\n";
    return g_failed == 0 ? 0 : 1;
}
