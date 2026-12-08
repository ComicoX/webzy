// Small dependency-free JSON reader/writer. Chosen over nlohmann/json so the TV build has no
// third-party dependency to cross-compile. Strict RFC 8259 parsing; UTF-8 in and out.
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace util {

class Json {
public:
    enum class Type { Null, Bool, Number, String, Array, Object };

    Json() = default;
    static Json null() { return {}; }
    static Json boolean(bool v) { Json j; j.type_ = Type::Bool; j.b_ = v; return j; }
    static Json integer(int64_t v) { Json j; j.type_ = Type::Number; j.i_ = v; j.d_ = static_cast<double>(v); j.is_int_ = true; return j; }
    static Json number(double v) { Json j; j.type_ = Type::Number; j.d_ = v; return j; }
    static Json string(std::string v) { Json j; j.type_ = Type::String; j.s_ = std::move(v); return j; }
    static Json array() { Json j; j.type_ = Type::Array; return j; }
    static Json object() { Json j; j.type_ = Type::Object; return j; }

    Type type() const { return type_; }
    bool is_null() const { return type_ == Type::Null; }
    bool is_bool() const { return type_ == Type::Bool; }
    bool is_number() const { return type_ == Type::Number; }
    bool is_string() const { return type_ == Type::String; }
    bool is_array() const { return type_ == Type::Array; }
    bool is_object() const { return type_ == Type::Object; }
    bool is_integer() const { return type_ == Type::Number && is_int_; }

    bool as_bool(bool def = false) const { return is_bool() ? b_ : def; }
    int64_t as_int(int64_t def = 0) const {
        if (!is_number()) return def;
        if (is_int_) return i_;
        return d_ >= -0x1p63 && d_ < 0x1p63 ? static_cast<int64_t>(d_) : def;
    }
    double as_double(double def = 0) const { return is_number() ? d_ : def; }
    const std::string& as_string() const { return s_; }  // empty unless is_string()

    // Arrays
    size_t size() const { return is_array() ? vals_.size() : (is_object() ? vals_.size() : 0); }
    const Json& operator[](size_t i) const { return vals_.at(i); }
    const std::vector<Json>& items() const { return vals_; }  // array elements or object values
    Json& push(Json v) { vals_.push_back(std::move(v)); return vals_.back(); }

    // Objects (insertion order kept; duplicate keys: last wins on lookup)
    const Json* find(std::string_view key) const;
    const Json& get(std::string_view key) const;  // returns a null Json when absent
    const std::vector<std::string>& keys() const { return keys_; }
    Json& set(std::string key, Json v);

    std::string dump() const;  // compact

private:
    Type type_ = Type::Null;
    bool b_ = false, is_int_ = false;
    int64_t i_ = 0;
    double d_ = 0;
    std::string s_;
    std::vector<std::string> keys_;
    std::vector<Json> vals_;
};

struct JsonParseOptions {
    // Keep an unpaired \uD800-\uDFFF escape (stored as the three bytes a strict UTF-8 decoder rejects)
    // instead of failing the whole document. Protocol validators then reject it, as Open Watch Party requires.
    bool allow_lone_surrogates = false;
    // Accept numbers that overflow a double (1e400) as +/-infinity; they are valid JSON text, just not ints.
    bool allow_non_finite = false;
};

// Returns nullopt on any syntax error, trailing garbage, invalid UTF-8 escape, or nesting > 128.
std::optional<Json> parse_json(std::string_view text, JsonParseOptions opts = {});

}  // namespace util
