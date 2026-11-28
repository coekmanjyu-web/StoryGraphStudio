#pragma once

#include <cctype>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

namespace storygraph {

class JsonValue {
public:
    using Object = std::map<std::string, JsonValue>;
    using Array = std::vector<JsonValue>;
    using Storage = std::variant<std::nullptr_t, bool, double, std::string, Array, Object>;

    JsonValue() : data_(nullptr) {}
    JsonValue(std::nullptr_t) : data_(nullptr) {}
    JsonValue(bool v) : data_(v) {}
    JsonValue(int v) : data_(static_cast<double>(v)) {}
    JsonValue(int64_t v) : data_(static_cast<double>(v)) {}
    JsonValue(double v) : data_(v) {}
    JsonValue(const char* v) : data_(std::string(v)) {}
    JsonValue(std::string v) : data_(std::move(v)) {}
    JsonValue(Array v) : data_(std::move(v)) {}
    JsonValue(Object v) : data_(std::move(v)) {}

    static JsonValue object() { return JsonValue(Object{}); }
    static JsonValue array() { return JsonValue(Array{}); }

    bool is_null() const { return std::holds_alternative<std::nullptr_t>(data_); }
    bool is_bool() const { return std::holds_alternative<bool>(data_); }
    bool is_number() const { return std::holds_alternative<double>(data_); }
    bool is_string() const { return std::holds_alternative<std::string>(data_); }
    bool is_array() const { return std::holds_alternative<Array>(data_); }
    bool is_object() const { return std::holds_alternative<Object>(data_); }

    bool as_bool(bool def = false) const {
        return is_bool() ? std::get<bool>(data_) : def;
    }
    double as_double(double def = 0.0) const {
        return is_number() ? std::get<double>(data_) : def;
    }
    int as_int(int def = 0) const {
        return is_number() ? static_cast<int>(std::llround(std::get<double>(data_))) : def;
    }
    int64_t as_i64(int64_t def = 0) const {
        return is_number() ? static_cast<int64_t>(std::llround(std::get<double>(data_))) : def;
    }
    std::string as_string(const std::string& def = "") const {
        return is_string() ? std::get<std::string>(data_) : def;
    }
    const Array& as_array() const {
        static const Array empty{};
        return is_array() ? std::get<Array>(data_) : empty;
    }
    Array& as_array_mut() {
        if (!is_array()) data_ = Array{};
        return std::get<Array>(data_);
    }
    const Object& as_object() const {
        static const Object empty{};
        return is_object() ? std::get<Object>(data_) : empty;
    }
    Object& as_object_mut() {
        if (!is_object()) data_ = Object{};
        return std::get<Object>(data_);
    }

    JsonValue& operator[](const std::string& key) {
        return as_object_mut()[key];
    }

    bool contains(const std::string& key) const {
        if (!is_object()) return false;
        const auto& obj = std::get<Object>(data_);
        return obj.find(key) != obj.end();
    }

    const JsonValue& at_or_null(const std::string& key) const {
        static const JsonValue null_val{};
        if (!is_object()) return null_val;
        const auto& obj = std::get<Object>(data_);
        auto it = obj.find(key);
        return it != obj.end() ? it->second : null_val;
    }

    void push_back(JsonValue val) {
        as_array_mut().push_back(std::move(val));
    }

    std::string dump(int indent = 2) const {
        std::ostringstream oss;
        dump_impl(oss, indent, 0);
        return oss.str();
    }

    static JsonValue parse(const std::string& input) {
        size_t pos = 0;
        JsonValue val = parse_value(input, pos);
        skip_ws(input, pos);
        if (pos != input.size()) {
            throw std::runtime_error("Trailing characters in JSON");
        }
        return val;
    }

private:
    Storage data_;

    static void escape_string(std::ostringstream& oss, const std::string& s) {
        oss << '"';
        for (unsigned char c : s) {
            switch (c) {
                case '"': oss << "\\\""; break;
                case '\\': oss << "\\\\"; break;
                case '\b': oss << "\\b"; break;
                case '\f': oss << "\\f"; break;
                case '\n': oss << "\\n"; break;
                case '\r': oss << "\\r"; break;
                case '\t': oss << "\\t"; break;
                default:
                    if (c < 0x20) {
                        oss << "\\u" << std::hex << std::setw(4) << std::setfill('0')
                            << static_cast<int>(c) << std::dec;
                    } else {
                        oss << static_cast<char>(c);
                    }
            }
        }
        oss << '"';
    }

    void dump_impl(std::ostringstream& oss, int indent, int depth) const {
        if (is_null()) {
            oss << "null";
        } else if (is_bool()) {
            oss << (std::get<bool>(data_) ? "true" : "false");
        } else if (is_number()) {
            double v = std::get<double>(data_);
            if (std::floor(v) == v && std::abs(v) < 1e15) {
                oss << static_cast<int64_t>(v);
            } else {
                oss << std::setprecision(12) << v;
            }
        } else if (is_string()) {
            escape_string(oss, std::get<std::string>(data_));
        } else if (is_array()) {
            const auto& arr = std::get<Array>(data_);
            if (arr.empty()) {
                oss << "[]";
                return;
            }
            oss << '[';
            for (size_t i = 0; i < arr.size(); ++i) {
                if (i > 0) oss << ',';
                if (indent > 0) {
                    oss << '\n' << std::string((depth + 1) * indent, ' ');
                }
                arr[i].dump_impl(oss, indent, depth + 1);
            }
            if (indent > 0) {
                oss << '\n' << std::string(depth * indent, ' ');
            }
            oss << ']';
        } else if (is_object()) {
            const auto& obj = std::get<Object>(data_);
            if (obj.empty()) {
                oss << "{}";
                return;
            }
            oss << '{';
            bool first = true;
            for (const auto& [k, v] : obj) {
                if (!first) oss << ',';
                first = false;
                if (indent > 0) {
                    oss << '\n' << std::string((depth + 1) * indent, ' ');
                }
                escape_string(oss, k);
                oss << (indent > 0 ? ": " : ":");
                v.dump_impl(oss, indent, depth + 1);
            }
            if (indent > 0) {
                oss << '\n' << std::string(depth * indent, ' ');
            }
            oss << '}';
        }
    }

    static void skip_ws(const std::string& s, size_t& pos) {
        while (pos < s.size() && (s[pos] == ' ' || s[pos] == '\t' || s[pos] == '\n' || s[pos] == '\r')) {
            ++pos;
        }
    }

    static JsonValue parse_value(const std::string& s, size_t& pos) {
        skip_ws(s, pos);
        if (pos >= s.size()) throw std::runtime_error("Unexpected end of JSON");
        char c = s[pos];
        if (c == '{') return parse_object(s, pos);
        if (c == '[') return parse_array(s, pos);
        if (c == '"') return JsonValue(parse_string(s, pos));
        if (c == 't') {
            if (s.compare(pos, 4, "true") == 0) { pos += 4; return JsonValue(true); }
            throw std::runtime_error("Invalid token");
        }
        if (c == 'f') {
            if (s.compare(pos, 5, "false") == 0) { pos += 5; return JsonValue(false); }
            throw std::runtime_error("Invalid token");
        }
        if (c == 'n') {
            if (s.compare(pos, 4, "null") == 0) { pos += 4; return JsonValue(nullptr); }
            throw std::runtime_error("Invalid token");
        }
        if (c == '-' || (c >= '0' && c <= '9')) return parse_number(s, pos);
        throw std::runtime_error("Unexpected character in JSON");
    }

    static JsonValue parse_object(const std::string& s, size_t& pos) {
        ++pos; // '{'
        Object obj;
        skip_ws(s, pos);
        if (pos < s.size() && s[pos] == '}') { ++pos; return JsonValue(std::move(obj)); }
        while (pos < s.size()) {
            skip_ws(s, pos);
            if (pos >= s.size() || s[pos] != '"') throw std::runtime_error("Expected string key");
            std::string key = parse_string(s, pos);
            skip_ws(s, pos);
            if (pos >= s.size() || s[pos] != ':') throw std::runtime_error("Expected ':'");
            ++pos;
            obj[std::move(key)] = parse_value(s, pos);
            skip_ws(s, pos);
            if (pos < s.size() && s[pos] == ',') { ++pos; continue; }
            if (pos < s.size() && s[pos] == '}') { ++pos; return JsonValue(std::move(obj)); }
            throw std::runtime_error("Expected ',' or '}'");
        }
        throw std::runtime_error("Unterminated object");
    }

    static JsonValue parse_array(const std::string& s, size_t& pos) {
        ++pos; // '['
        Array arr;
        skip_ws(s, pos);
        if (pos < s.size() && s[pos] == ']') { ++pos; return JsonValue(std::move(arr)); }
        while (pos < s.size()) {
            arr.push_back(parse_value(s, pos));
            skip_ws(s, pos);
            if (pos < s.size() && s[pos] == ',') { ++pos; continue; }
            if (pos < s.size() && s[pos] == ']') { ++pos; return JsonValue(std::move(arr)); }
            throw std::runtime_error("Expected ',' or ']'");
        }
        throw std::runtime_error("Unterminated array");
    }

    static void append_utf8(std::string& out, uint32_t cp) {
        if (cp <= 0x7F) {
            out.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FF) {
            out.push_back(static_cast<char>(0xC0 | ((cp >> 6) & 0x1F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp <= 0xFFFF) {
            out.push_back(static_cast<char>(0xE0 | ((cp >> 12) & 0x0F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | ((cp >> 18) & 0x07)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }

    static std::string parse_string(const std::string& s, size_t& pos) {
        ++pos; // '"'
        std::string out;
        while (pos < s.size()) {
            char c = s[pos++];
            if (c == '"') return out;
            if (c == '\\') {
                if (pos >= s.size()) throw std::runtime_error("Incomplete escape");
                char esc = s[pos++];
                switch (esc) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        if (pos + 4 > s.size()) throw std::runtime_error("Invalid unicode escape");
                        for (size_t k = 0; k < 4; ++k) {
                            if (!std::isxdigit(static_cast<unsigned char>(s[pos + k]))) {
                                throw std::runtime_error("Invalid hex in unicode escape");
                            }
                        }
                        uint32_t cp = static_cast<uint32_t>(std::stoul(s.substr(pos, 4), nullptr, 16));
                        pos += 4;
                        if (cp >= 0xD800 && cp <= 0xDBFF &&
                            pos + 6 <= s.size() && s[pos] == '\\' && s[pos + 1] == 'u') {
                            bool ok_hex = true;
                            for (size_t k = 0; k < 4; ++k) {
                                if (!std::isxdigit(static_cast<unsigned char>(s[pos + 2 + k]))) {
                                    ok_hex = false;
                                    break;
                                }
                            }
                            if (ok_hex) {
                                uint32_t low = static_cast<uint32_t>(std::stoul(s.substr(pos + 2, 4), nullptr, 16));
                                if (low >= 0xDC00 && low <= 0xDFFF) {
                                    pos += 6;
                                    cp = 0x10000u + (((cp - 0xD800u) << 10) | (low - 0xDC00u));
                                }
                            }
                        }
                        append_utf8(out, cp);
                        break;
                    }
                    default: throw std::runtime_error("Unknown escape sequence");
                }
            } else {
                out.push_back(c);
            }
        }
        throw std::runtime_error("Unterminated string");
    }

    static JsonValue parse_number(const std::string& s, size_t& pos) {
        size_t start = pos;
        if (s[pos] == '-') ++pos;
        while (pos < s.size() && std::isdigit(static_cast<unsigned char>(s[pos]))) ++pos;
        if (pos < s.size() && s[pos] == '.') {
            ++pos;
            while (pos < s.size() && std::isdigit(static_cast<unsigned char>(s[pos]))) ++pos;
        }
        if (pos < s.size() && (s[pos] == 'e' || s[pos] == 'E')) {
            ++pos;
            if (pos < s.size() && (s[pos] == '+' || s[pos] == '-')) ++pos;
            while (pos < s.size() && std::isdigit(static_cast<unsigned char>(s[pos]))) ++pos;
        }
        if (pos == start || (s[start] == '-' && pos == start + 1)) {
            throw std::runtime_error("Invalid number");
        }
        double val = std::stod(s.substr(start, pos - start));
        return JsonValue(val);
    }
};

} // namespace storygraph
