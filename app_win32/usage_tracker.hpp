#pragma once

#include "ai_client.hpp"
#include "storygraph/json_lite.hpp"

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace storygraph::win32 {

struct ModelUsageRecord {
    std::string key; // provider + ":" + model
    std::string provider;
    std::string model;
    int64_t request_count = 0;
    int64_t input_tokens = 0;
    int64_t output_tokens = 0;
    int64_t thinking_tokens = 0;
    int64_t cache_read_tokens = 0;
    int64_t cache_write_tokens = 0;
    int64_t cache_supported_requests = 0;
    int64_t cache_supported_input_tokens = 0;
    int64_t last_input = 0;
    int64_t last_output = 0;
    int64_t last_cache_read = 0;
    bool last_cache_supported = false;
    std::string last_updated;
};

struct UsageHistoryEntry {
    std::string timestamp;
    std::string task_type;
    std::string provider;
    std::string model;
    int64_t input_tokens = 0;
    int64_t output_tokens = 0;
    int64_t thinking_tokens = 0;
    bool cache_supported = false;
    int64_t cache_read_tokens = 0;
    int64_t cache_write_tokens = 0;
    int64_t latency_ms = 0;
};

class UsageTracker {
public:
    static std::string make_key(const std::string& provider, const std::string& model);

    void set_storage_path(std::filesystem::path path);
    bool load();
    bool save() const;

    void record(
        const std::string& provider,
        const std::string& model,
        const std::string& task_type,
        const TokenUsageMetrics& metrics);

    bool clear_model(const std::string& key);
    void clear_all();

    bool export_csv(const std::filesystem::path& output_path, std::string* error_out = nullptr) const;
    storygraph::JsonValue to_json(const std::string& active_provider, const std::string& active_model) const;

    const std::map<std::string, ModelUsageRecord>& models() const { return models_; }
    const std::vector<UsageHistoryEntry>& history() const { return history_; }

private:
    std::filesystem::path storage_path_;
    std::map<std::string, ModelUsageRecord> models_;
    std::vector<UsageHistoryEntry> history_;

    static std::string current_timestamp_str();
};

} // namespace storygraph::win32
