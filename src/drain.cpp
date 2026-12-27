#include "logdrain/drain.hpp"

#include <algorithm>
#include <cctype>
#include <sstream>

namespace logdrain {

std::string LogCluster::template_str() const {
    std::ostringstream oss;
    for (std::size_t i = 0; i < tokens.size(); ++i) {
        if (i > 0) {
            oss << ' ';
        }
        oss << tokens[i];
    }
    return oss.str();
}

DrainTree::DrainTree(DrainConfig config)
    : config_(config),
      max_prefix_depth_(config.depth > 2 ? config.depth - 2 : 0) {
    if (config_.max_children == 0) {
        config_.max_children = 1;
    }
    if (config_.max_clusters == 0) {
        config_.max_clusters = 1;
    }
    if (config_.similarity_threshold < 0.0) {
        config_.similarity_threshold = 0.0;
    } else if (config_.similarity_threshold > 1.0) {
        config_.similarity_threshold = 1.0;
    }
}

bool DrainTree::is_dynamic_prefix(const std::string& token) noexcept {
    if (token == kWildcard || token == "<NUM>" || token == "<IP>" ||
        token == "<UUID>" || token == "<HEX>") {
        return true;
    }
    for (unsigned char c : token) {
        if (std::isdigit(c)) {
            return true;
        }
    }
    return false;
}

double DrainTree::compute_similarity(const std::vector<std::string>& pattern,
                                     const std::vector<std::string>& message,
                                     std::size_t& wildcard_count) noexcept {
    wildcard_count = 0;
    if (pattern.size() != message.size()) {
        return 0.0;
    }
    if (pattern.empty()) {
        return 1.0;
    }
    std::size_t matches = 0;
    for (std::size_t i = 0; i < pattern.size(); ++i) {
        if (pattern[i] == kWildcard) {
            ++wildcard_count;
        } else if (pattern[i] == message[i]) {
            ++matches;
        }
    }
    return static_cast<double>(matches) / static_cast<double>(pattern.size());
}

std::vector<std::size_t>* DrainTree::tree_search(const std::vector<std::string>& tokens) {
    auto len_it = root_by_length_.find(tokens.size());
    if (len_it == root_by_length_.end()) {
        return nullptr;
    }
    Node* current = &len_it->second;
    std::size_t depth_limit = std::min(max_prefix_depth_, tokens.size());

    for (std::size_t d = 0; d < depth_limit; ++d) {
        const std::string& key = tokens[d];
        auto it = current->children.find(key);
        if (it != current->children.end()) {
            current = &it->second;
            continue;
        }
        auto wild_it = current->children.find(kWildcard);
        if (wild_it != current->children.end()) {
            current = &wild_it->second;
            continue;
        }
        return nullptr;
    }
    return &current->cluster_ids;
}

void DrainTree::insert_into_tree(const std::vector<std::string>& tokens, std::size_t cluster_id) {
    Node* current = &root_by_length_[tokens.size()];
    std::size_t depth_limit = std::min(max_prefix_depth_, tokens.size());

    for (std::size_t d = 0; d < depth_limit; ++d) {
        const std::string& token = tokens[d];
        const bool force_wildcard = is_dynamic_prefix(token);

        if (force_wildcard) {
            current = &current->children[kWildcard];
            continue;
        }

        auto existing = current->children.find(token);
        if (existing != current->children.end()) {
            current = &existing->second;
            continue;
        }

        // Reserve one slot for the wildcard fallback so children never exceed max_children.
        const bool has_wildcard = current->children.find(kWildcard) != current->children.end();
        const std::size_t non_wild_cap = has_wildcard ? config_.max_children : (config_.max_children > 1 ? config_.max_children - 1 : 0);
        if (current->children.size() < non_wild_cap) {
            current = &current->children[token];
        } else {
            current = &current->children[kWildcard];
        }
    }
    current->cluster_ids.push_back(cluster_id);
}

std::size_t DrainTree::find_best_cluster(const std::vector<std::size_t>& candidate_ids,
                                         const std::vector<std::string>& tokens,
                                         double& out_similarity) const noexcept {
    double best_sim = -1.0;
    std::size_t best_wildcards = 0;
    std::size_t best_id = clusters_.size();

    for (std::size_t id : candidate_ids) {
        std::size_t wildcards = 0;
        double sim = compute_similarity(clusters_[id].tokens, tokens, wildcards);
        if (sim > best_sim || (sim == best_sim && wildcards > best_wildcards)) {
            best_sim = sim;
            best_wildcards = wildcards;
            best_id = id;
        }
    }
    out_similarity = best_sim < 0.0 ? 0.0 : best_sim;
    return best_id;
}

void DrainTree::update_template(LogCluster& cluster, const std::vector<std::string>& tokens) {
    for (std::size_t i = 0; i < cluster.tokens.size(); ++i) {
        if (cluster.tokens[i] != tokens[i]) {
            cluster.tokens[i] = kWildcard;
        }
    }
}

DrainResult DrainTree::add_log(const std::vector<std::string>& tokens,
                               std::size_t line_number,
                               bool is_error) {
    std::vector<std::size_t>* candidates = tree_search(tokens);
    if (candidates != nullptr && !candidates->empty()) {
        double best_sim = 0.0;
        std::size_t best_id = find_best_cluster(*candidates, tokens, best_sim);
        if (best_id < clusters_.size() && best_sim >= config_.similarity_threshold) {
            LogCluster& cluster = clusters_[best_id];
            update_template(cluster, tokens);
            ++cluster.count;
            cluster.last_seen_line = line_number;
            if (is_error) {
                ++cluster.error_count;
            }
            return DrainResult{cluster.id, false, best_sim, cluster.template_str()};
        }
    }

    if (clusters_.size() >= config_.max_clusters) {
        if (candidates != nullptr && !candidates->empty()) {
            double best_sim = 0.0;
            std::size_t best_id = find_best_cluster(*candidates, tokens, best_sim);
            LogCluster& cluster = clusters_[best_id];
            update_template(cluster, tokens);
            ++cluster.count;
            cluster.last_seen_line = line_number;
            if (is_error) {
                ++cluster.error_count;
            }
            return DrainResult{cluster.id, false, best_sim, cluster.template_str()};
        }
        LogCluster& fallback = clusters_.back();
        ++fallback.count;
        fallback.last_seen_line = line_number;
        if (is_error) {
            ++fallback.error_count;
        }
        return DrainResult{fallback.id, false, 0.0, fallback.template_str()};
    }

    LogCluster cluster;
    cluster.id = clusters_.size();
    cluster.tokens = tokens;
    cluster.count = 1;
    cluster.first_seen_line = line_number;
    cluster.last_seen_line = line_number;
    cluster.error_count = is_error ? 1 : 0;
    clusters_.push_back(std::move(cluster));

    insert_into_tree(tokens, clusters_.back().id);
    return DrainResult{clusters_.back().id, true, 1.0, clusters_.back().template_str()};
}

std::vector<LogCluster> DrainTree::top_clusters(std::size_t limit) const {
    std::vector<LogCluster> sorted = clusters_;
    std::sort(sorted.begin(), sorted.end(), [](const LogCluster& a, const LogCluster& b) {
        if (a.count != b.count) {
            return a.count > b.count;
        }
        return a.id < b.id;
    });
    if (sorted.size() > limit) {
        sorted.resize(limit);
    }
    return sorted;
}

}  // namespace logdrain
