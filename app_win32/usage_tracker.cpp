#include "usage_tracker.hpp"
#include "storygraph/utf8_path.hpp"

#include <ctime>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace storygraph::win32 {
namespace {

std::string csv_escape(const std::string& s) {
    std::string out = "\"";
    for (char c : s) {
        if (c == '"') out += "\"\"";
        else out.push_back(c);
    }
    out.push_back('"');
    return out;
}

double compute_hit_rate(int64_t cache_read, int64_t cache_input_denom, int64_t cache_reqs) {
    if (cache_reqs <= 0 || cache_input_denom <= 0) return -1.0;
    double pct = (static_cast<double>(cache_read) * 100.0) / static_cast<double>(cache_input_denom);
    if (pct < 0.0) pct = 0.0;
    if (pct > 100.0) pct = 100.0;
    return pct;
}

} // namespace

std::string UsageTracker::make_key(const std::string& provider, const std::string& model) {
    return (provider.empty() ? "unknown" : provider) + ":" + (model.empty() ? "unknown" : model);
}

std::string UsageTracker::current_timestamp_str() {
    std::time_t now = std::time(nullptr);
    std::tm tm_now{};
#ifdef _WIN32
    localtime_s(&tm_now, &now);
#else
    localtime_r(&now, &tm_now);
#endif
    std::ostringstream oss;
    oss << std::put_time(&tm_now, "%Y-%m-%d %H:%M:%S");
    return oss.str();
}

void UsageTracker::set_storage_path(std::filesystem::path path) {
    storage_path_ = std::move(path);
}

bool UsageTracker::load() {
    models_.clear();
    history_.clear();
    if (storage_path_.empty()) return false;
    std::error_code ec;
    if (!std::filesystem::exists(storage_path_, ec)) return true;

    std::ifstream ifs(storage_path_, std::ios::binary);
    if (!ifs) return false;
    std::ostringstream oss;
    oss << ifs.rdbuf();
    try {
        JsonValue root = JsonValue::parse(oss.str());
        for (const auto& item : root.at_or_null("models").as_array()) {
            ModelUsageRecord r;
            r.provider = item.at_or_null("provider").as_string();
            r.model = item.at_or_null("model").as_string();
            r.key = item.at_or_null("key").as_string(make_key(r.provider, r.model));
            r.request_count = item.at_or_null("requestCount").as_i64(0);
            r.input_tokens = item.at_or_null("inputTokens").as_i64(0);
            r.output_tokens = item.at_or_null("outputTokens").as_i64(0);
            r.thinking_tokens = item.at_or_null("thinkingTokens").as_i64(0);
            r.cache_read_tokens = item.at_or_null("cacheReadTokens").as_i64(0);
            r.cache_write_tokens = item.at_or_null("cacheWriteTokens").as_i64(0);
            r.cache_supported_requests = item.at_or_null("cacheSupportedRequests").as_i64(0);
            r.cache_supported_input_tokens = item.at_or_null("cacheSupportedInputTokens").as_i64(0);
            r.last_input = item.at_or_null("lastInput").as_i64(0);
            r.last_output = item.at_or_null("lastOutput").as_i64(0);
            r.last_cache_read = item.at_or_null("lastCacheRead").as_i64(0);
            r.last_cache_supported = item.at_or_null("lastCacheSupported").as_bool(false);
            r.last_updated = item.at_or_null("lastUpdated").as_string();
            if (!r.key.empty()) models_[r.key] = std::move(r);
        }
        for (const auto& item : root.at_or_null("history").as_array()) {
            UsageHistoryEntry h;
            h.timestamp = item.at_or_null("timestamp").as_string();
            h.task_type = item.at_or_null("taskType").as_string();
            h.provider = item.at_or_null("provider").as_string();
            h.model = item.at_or_null("model").as_string();
            h.input_tokens = item.at_or_null("inputTokens").as_i64(0);
            h.output_tokens = item.at_or_null("outputTokens").as_i64(0);
            h.thinking_tokens = item.at_or_null("thinkingTokens").as_i64(0);
            h.cache_supported = item.at_or_null("cacheSupported").as_bool(false);
            h.cache_read_tokens = item.at_or_null("cacheReadTokens").as_i64(0);
            h.cache_write_tokens = item.at_or_null("cacheWriteTokens").as_i64(0);
            h.latency_ms = item.at_or_null("latencyMs").as_i64(0);
            history_.push_back(std::move(h));
        }
        return true;
    } catch (...) {
        return false;
    }
}

bool UsageTracker::save() const {
    if (storage_path_.empty()) return false;
    std::error_code ec;
    std::filesystem::create_directories(storage_path_.parent_path(), ec);

    JsonValue root = JsonValue::object();
    JsonValue marr = JsonValue::array();
    for (const auto& [k, r] : models_) {
        JsonValue item = JsonValue::object();
        item["key"] = r.key;
        item["provider"] = r.provider;
        item["model"] = r.model;
        item["requestCount"] = r.request_count;
        item["inputTokens"] = r.input_tokens;
        item["outputTokens"] = r.output_tokens;
        item["thinkingTokens"] = r.thinking_tokens;
        item["cacheReadTokens"] = r.cache_read_tokens;
        item["cacheWriteTokens"] = r.cache_write_tokens;
        item["cacheSupportedRequests"] = r.cache_supported_requests;
        item["cacheSupportedInputTokens"] = r.cache_supported_input_tokens;
        item["lastInput"] = r.last_input;
        item["lastOutput"] = r.last_output;
        item["lastCacheRead"] = r.last_cache_read;
        item["lastCacheSupported"] = r.last_cache_supported;
        item["lastUpdated"] = r.last_updated;
        marr.push_back(std::move(item));
    }
    root["models"] = std::move(marr);

    JsonValue harr = JsonValue::array();
    for (const auto& h : history_) {
        JsonValue item = JsonValue::object();
        item["timestamp"] = h.timestamp;
        item["taskType"] = h.task_type;
        item["provider"] = h.provider;
        item["model"] = h.model;
        item["inputTokens"] = h.input_tokens;
        item["outputTokens"] = h.output_tokens;
        item["thinkingTokens"] = h.thinking_tokens;
        item["cacheSupported"] = h.cache_supported;
        item["cacheReadTokens"] = h.cache_read_tokens;
        item["cacheWriteTokens"] = h.cache_write_tokens;
        item["latencyMs"] = h.latency_ms;
        harr.push_back(std::move(item));
    }
    root["history"] = std::move(harr);

    std::ofstream ofs(storage_path_, std::ios::binary | std::ios::trunc);
    if (!ofs) return false;
    ofs << root.dump(2) << "\n";
    return ofs.good();
}

void UsageTracker::record(
    const std::string& provider,
    const std::string& model,
    const std::string& task_type,
    const TokenUsageMetrics& metrics) {
    if (!metrics.usage_present) return;

    std::string key = make_key(provider, model);
    std::string now_str = current_timestamp_str();

    auto& rec = models_[key];
    rec.key = key;
    rec.provider = provider;
    rec.model = model;
    rec.request_count += 1;
    rec.input_tokens += metrics.input_tokens;
    rec.output_tokens += metrics.output_tokens;
    rec.thinking_tokens += metrics.thinking_tokens;
    if (metrics.cache_supported) {
        rec.cache_supported_requests += 1;
        rec.cache_supported_input_tokens += metrics.input_tokens;
        rec.cache_read_tokens += metrics.cache_read_tokens;
        rec.cache_write_tokens += metrics.cache_write_tokens;
    }
    rec.last_input = metrics.input_tokens;
    rec.last_output = metrics.output_tokens;
    rec.last_cache_read = metrics.cache_read_tokens;
    rec.last_cache_supported = metrics.cache_supported;
    rec.last_updated = now_str;

    UsageHistoryEntry h;
    h.timestamp = now_str;
    h.task_type = task_type;
    h.provider = provider;
    h.model = model;
    h.input_tokens = metrics.input_tokens;
    h.output_tokens = metrics.output_tokens;
    h.thinking_tokens = metrics.thinking_tokens;
    h.cache_supported = metrics.cache_supported;
    h.cache_read_tokens = metrics.cache_read_tokens;
    h.cache_write_tokens = metrics.cache_write_tokens;
    h.latency_ms = metrics.latency_ms;

    history_.insert(history_.begin(), std::move(h));
    if (history_.size() > 50) {
        history_.resize(50);
    }
    save();
}

bool UsageTracker::clear_model(const std::string& key) {
    if (models_.erase(key) == 0) return false;
    save();
    return true;
}

void UsageTracker::clear_all() {
    models_.clear();
    history_.clear();
    save();
}

bool UsageTracker::export_csv(const std::filesystem::path& output_path, std::string* error_out) const {
    std::ofstream ofs(output_path, std::ios::binary | std::ios::trunc);
    if (!ofs) {
        if (error_out) *error_out = "无法打开导出路径：" + path_to_utf8(output_path);
        return false;
    }
    // 写入 UTF-8 BOM 防止 Excel 中文乱码
    const unsigned char bom[3] = {0xEF, 0xBB, 0xBF};
    ofs.write(reinterpret_cast<const char*>(bom), 3);

    ofs << "模型维度汇总\n";
    ofs << "提供商,模型,调用次数,总输入Token,总输出Token,思考Token,缓存命中Token,缓存写入Token,缓存命中率,最近更新时间\n";
    for (const auto& [_, r] : models_) {
        double rate = compute_hit_rate(r.cache_read_tokens, r.cache_supported_input_tokens, r.cache_supported_requests);
        std::ostringstream rate_ss;
        if (rate < 0.0) rate_ss << "不支持";
        else rate_ss << std::fixed << std::setprecision(1) << rate << "%";

        ofs << csv_escape(r.provider) << ","
            << csv_escape(r.model) << ","
            << r.request_count << ","
            << r.input_tokens << ","
            << r.output_tokens << ","
            << r.thinking_tokens << ","
            << r.cache_read_tokens << ","
            << r.cache_write_tokens << ","
            << csv_escape(rate_ss.str()) << ","
            << csv_escape(r.last_updated) << "\n";
    }

    ofs << "\n最近调用明细\n";
    ofs << "时间,任务类型,提供商,模型,输入Token,输出Token,思考Token,缓存命中Token,支持缓存,耗时(ms)\n";
    for (const auto& h : history_) {
        ofs << csv_escape(h.timestamp) << ","
            << csv_escape(h.task_type) << ","
            << csv_escape(h.provider) << ","
            << csv_escape(h.model) << ","
            << h.input_tokens << ","
            << h.output_tokens << ","
            << h.thinking_tokens << ","
            << h.cache_read_tokens << ","
            << (h.cache_supported ? "是" : "不支持") << ","
            << h.latency_ms << "\n";
    }

    if (!ofs.good()) {
        if (error_out) *error_out = "写入 CSV 时发生错误";
        return false;
    }
    return true;
}

JsonValue UsageTracker::to_json(const std::string& active_provider, const std::string& active_model) const {
    JsonValue root = JsonValue::object();

    int64_t tot_req = 0, tot_in = 0, tot_out = 0, tot_think = 0, tot_cread = 0, tot_cwrite = 0;
    int64_t tot_c_reqs = 0, tot_c_in = 0;

    JsonValue marr = JsonValue::array();
    std::string active_key = make_key(active_provider, active_model);
    JsonValue active_obj = JsonValue::object();
    bool has_active = false;

    for (const auto& [k, r] : models_) {
        tot_req += r.request_count;
        tot_in += r.input_tokens;
        tot_out += r.output_tokens;
        tot_think += r.thinking_tokens;
        tot_cread += r.cache_read_tokens;
        tot_cwrite += r.cache_write_tokens;
        tot_c_reqs += r.cache_supported_requests;
        tot_c_in += r.cache_supported_input_tokens;

        double rate = compute_hit_rate(r.cache_read_tokens, r.cache_supported_input_tokens, r.cache_supported_requests);
        JsonValue item = JsonValue::object();
        item["key"] = r.key;
        item["provider"] = r.provider;
        item["model"] = r.model;
        item["requestCount"] = r.request_count;
        item["inputTokens"] = r.input_tokens;
        item["outputTokens"] = r.output_tokens;
        item["thinkingTokens"] = r.thinking_tokens;
        item["cacheReadTokens"] = r.cache_read_tokens;
        item["cacheWriteTokens"] = r.cache_write_tokens;
        item["cacheSupported"] = (r.cache_supported_requests > 0);
        item["cacheHitRate"] = rate;
        item["lastInput"] = r.last_input;
        item["lastOutput"] = r.last_output;
        item["lastCacheRead"] = r.last_cache_read;
        item["lastCacheSupported"] = r.last_cache_supported;
        item["lastUpdated"] = r.last_updated;
        if (k == active_key) {
            active_obj = item;
            has_active = true;
        }
        marr.push_back(std::move(item));
    }

    JsonValue sum = JsonValue::object();
    sum["totalRequests"] = tot_req;
    sum["totalInputTokens"] = tot_in;
    sum["totalOutputTokens"] = tot_out;
    sum["totalThinkingTokens"] = tot_think;
    sum["totalCacheReadTokens"] = tot_cread;
    sum["totalCacheWriteTokens"] = tot_cwrite;
    sum["cacheSupported"] = (tot_c_reqs > 0);
    sum["overallCacheHitRate"] = compute_hit_rate(tot_cread, tot_c_in, tot_c_reqs);

    if (!has_active) {
        active_obj["key"] = active_key;
        active_obj["provider"] = active_provider;
        active_obj["model"] = active_model;
        active_obj["requestCount"] = int64_t(0);
        active_obj["inputTokens"] = int64_t(0);
        active_obj["outputTokens"] = int64_t(0);
        active_obj["thinkingTokens"] = int64_t(0);
        active_obj["cacheReadTokens"] = int64_t(0);
        active_obj["cacheWriteTokens"] = int64_t(0);
        active_obj["cacheSupported"] = false;
        active_obj["cacheHitRate"] = -1.0;
    }

    JsonValue harr = JsonValue::array();
    for (const auto& h : history_) {
        JsonValue item = JsonValue::object();
        item["timestamp"] = h.timestamp;
        item["taskType"] = h.task_type;
        item["provider"] = h.provider;
        item["model"] = h.model;
        item["inputTokens"] = h.input_tokens;
        item["outputTokens"] = h.output_tokens;
        item["thinkingTokens"] = h.thinking_tokens;
        item["cacheSupported"] = h.cache_supported;
        item["cacheReadTokens"] = h.cache_read_tokens;
        item["cacheWriteTokens"] = h.cache_write_tokens;
        item["latencyMs"] = h.latency_ms;
        harr.push_back(std::move(item));
    }

    root["summary"] = std::move(sum);
    root["activeModel"] = std::move(active_obj);
    root["models"] = std::move(marr);
    root["history"] = std::move(harr);
    return root;
}

} // namespace storygraph::win32
