#pragma once

#include <cstddef>
#include <string>
#include <unordered_map>
#include <vector>

namespace logdrain {

struct DrainConfig {
    std::size_t depth = 4;
    double similarity_threshold = 0.5;
    std::size_t max_children = 100;
    std::size_t max_clusters = 10000;
};

struct LogCluster {
    std::size_t id = 0;
    std::vector<std::string> tokens;
    std::size_t count = 0;
    std::size_t first_seen_line = 0;
    std::size_t last_seen_line = 0;
    std::size_t error_count = 0;

    std::string template_str() const;
};

struct DrainResult {
    std::size_t cluster_id = 0;
    bool is_new = false;
    double similarity = 1.0;
    std::string template_str;
};

class DrainTree {
public:
    explicit DrainTree(DrainConfig config = {});

    DrainResult add_log(const std::vector<std::string>& tokens,
                        std::size_t line_number,
                        bool is_error = false);

    std::vector<LogCluster> top_clusters(std::size_t limit) const;
    const std::vector<LogCluster>& clusters() const noexcept { return clusters_; }
    std::size_t cluster_count() const noexcept { return clusters_.size(); }
    const DrainConfig& config() const noexcept { return config_; }

private:
    struct Node {
        std::unordered_map<std::string, Node> children;
        std::vector<std::size_t> cluster_ids;
    };

    static constexpr const char* kWildcard = "<*>";

    static bool is_dynamic_prefix(const std::string& token) noexcept;
    static double compute_similarity(const std::vector<std::string>& pattern,
                                     const std::vector<std::string>& message,
                                     std::size_t& wildcard_count) noexcept;

    std::vector<std::size_t>* tree_search(const std::vector<std::string>& tokens);
    void insert_into_tree(const std::vector<std::string>& tokens, std::size_t cluster_id);
    std::size_t find_best_cluster(const std::vector<std::size_t>& candidate_ids,
                                  const std::vector<std::string>& tokens,
                                  double& out_similarity) const noexcept;
    void update_template(LogCluster& cluster, const std::vector<std::string>& tokens);

    DrainConfig config_;
    std::size_t max_prefix_depth_;
    std::unordered_map<std::size_t, Node> root_by_length_;
    std::vector<LogCluster> clusters_;
};

}
