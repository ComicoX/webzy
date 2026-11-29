#include "util/json.h"

#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace util {

const Json* Json::find(std::string_view key) const {
    if (!is_object()) return nullptr;
    for (size_t i = keys_.size(); i-- > 0;)
        if (keys_[i] == key) return &vals_[i];
    return nullptr;
}
const Json& Json::get(std::string_view key) const {
    static const Json kNull;
    const Json* j = find(key);
    return j ? *j : kNull;
}
Json& Json::set(std::string key, Json v) {
    for (size_t i = 0; i < keys_.size(); ++i)
        if (keys_[i] == key) { vals_[i] = std::move(v); return vals_[i]; }
    keys_.push_back(std::move(key));
    vals_.push_back(std::move(v));
    return vals_.back();
}

namespace {

void put_utf8(std::string& out, uint32_t cp) {
    if (cp < 0x80) out.push_back(static_cast<char>(cp));
    else if (cp < 0x800) { out.push_back(static_cast<char>(0xC0 | (cp >> 6))); out.push_back(static_cast<char>(0x80 | (cp & 0x3F))); }
    else if (cp < 0x10000) { out.push_back(static_cast<char>(0xE0 | (cp >> 12))); out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F))); out.push_back(static_cast<char>(0x80 | (cp & 0x3F))); }
    else { out.push_back(static_cast<char>(0xF0 | (cp >> 18))); out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F))); out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F))); out.push_back(static_cast<char>(0x80 | (cp & 0x3F))); }
}

class Parser {
public:
    Parser(std::string_view t, JsonParseOptions o) : t_(t), o_(o) {}
    std::optional<Json> run() {
        ws();
        auto v = value(0);
        if (!v) return std::nullopt;
        ws();
        if (p_ != t_.size()) return std::nullopt;
        return v;
    }
private:
    std::string_view t_;
    JsonParseOptions o_;
    size_t p_ = 0;

    void ws() { while (p_ < t_.size() && (t_[p_] == ' ' || t_[p_] == '\t' || t_[p_] == '\n' || t_[p_] == '\r')) ++p_; }
    bool lit(std::string_view w) { if (t_.substr(p_, w.size()) == w) { p_ += w.size(); return true; } return false; }

    std::optional<Json> value(int depth) {
        if (depth > 128 || p_ >= t_.size()) return std::nullopt;
        const char c = t_[p_];
        if (c == '{') return object(depth);
        if (c == '[') return array(depth);
        if (c == '"') { auto s = str(); if (!s) return std::nullopt; return Json::string(std::move(*s)); }
        if (c == 't') return lit("true") ? std::optional<Json>(Json::boolean(true)) : std::nullopt;
        if (c == 'f') return lit("false") ? std::optional<Json>(Json::boolean(false)) : std::nullopt;
        if (c == 'n') return lit("null") ? std::optional<Json>(Json::null()) : std::nullopt;
        return number();
    }

    std::optional<Json> number() {
        const size_t start = p_;
        bool integral = true;
        if (p_ < t_.size() && t_[p_] == '-') ++p_;
        if (p_ >= t_.size()) return std::nullopt;
        if (t_[p_] == '0') ++p_;
        else if (t_[p_] >= '1' && t_[p_] <= '9') while (p_ < t_.size() && std::isdigit(static_cast<unsigned char>(t_[p_]))) ++p_;
        else return std::nullopt;
        if (p_ < t_.size() && t_[p_] == '.') {
            integral = false; ++p_;
            if (p_ >= t_.size() || !std::isdigit(static_cast<unsigned char>(t_[p_]))) return std::nullopt;
            while (p_ < t_.size() && std::isdigit(static_cast<unsigned char>(t_[p_]))) ++p_;
        }
        if (p_ < t_.size() && (t_[p_] == 'e' || t_[p_] == 'E')) {
            integral = false; ++p_;
            if (p_ < t_.size() && (t_[p_] == '+' || t_[p_] == '-')) ++p_;
            if (p_ >= t_.size() || !std::isdigit(static_cast<unsigned char>(t_[p_]))) return std::nullopt;
            while (p_ < t_.size() && std::isdigit(static_cast<unsigned char>(t_[p_]))) ++p_;
        }
        const std::string tok(t_.substr(start, p_ - start));
        if (integral) {
            errno = 0;
            char* end = nullptr;
            const long long v = std::strtoll(tok.c_str(), &end, 10);
            if (errno == 0 && end && *end == '\0') return Json::integer(v);
        }
        const double d = std::strtod(tok.c_str(), nullptr);
        if (!std::isfinite(d) && !o_.allow_non_finite) return std::nullopt;
        return Json::number(d);
    }

    bool hex4(uint32_t& out) {
        if (p_ + 4 > t_.size()) return false;
        out = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = t_[p_++];
            out <<= 4;
            if (c >= '0' && c <= '9') out |= static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') out |= static_cast<uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') out |= static_cast<uint32_t>(c - 'A' + 10);
            else return false;
        }
        return true;
    }

    std::optional<std::string> str() {
        ++p_;  // opening quote
        std::string out;
        while (p_ < t_.size()) {
            const unsigned char c = static_cast<unsigned char>(t_[p_++]);
            if (c == '"') return out;
            if (c < 0x20) return std::nullopt;
            if (c != '\\') { out.push_back(static_cast<char>(c)); continue; }
            if (p_ >= t_.size()) return std::nullopt;
            const char e = t_[p_++];
            switch (e) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    uint32_t cp;
                    if (!hex4(cp)) return std::nullopt;
                    if (cp >= 0xD800 && cp <= 0xDBFF) {
                        const size_t save = p_;
                        uint32_t lo = 0;
                        if (lit("\\u") && hex4(lo) && lo >= 0xDC00 && lo <= 0xDFFF) cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        else if (o_.allow_lone_surrogates) p_ = save;  // lone high surrogate: keep it, re-read what follows
                        else return std::nullopt;
                    } else if (cp >= 0xDC00 && cp <= 0xDFFF && !o_.allow_lone_surrogates) return std::nullopt;
                    put_utf8(out, cp);
                    break;
                }
                default: return std::nullopt;
            }
        }
        return std::nullopt;
    }

    std::optional<Json> array(int depth) {
        ++p_;
        Json a = Json::array();
        ws();
        if (p_ < t_.size() && t_[p_] == ']') { ++p_; return a; }
        for (;;) {
            ws();
            auto v = value(depth + 1);
            if (!v) return std::nullopt;
            a.push(std::move(*v));
            ws();
            if (p_ >= t_.size()) return std::nullopt;
            if (t_[p_] == ',') { ++p_; continue; }
            if (t_[p_] == ']') { ++p_; return a; }
            return std::nullopt;
        }
    }

    std::optional<Json> object(int depth) {
        ++p_;
        Json o = Json::object();
        ws();
        if (p_ < t_.size() && t_[p_] == '}') { ++p_; return o; }
        for (;;) {
            ws();
            if (p_ >= t_.size() || t_[p_] != '"') return std::nullopt;
            auto k = str();
            if (!k) return std::nullopt;
            ws();
            if (p_ >= t_.size() || t_[p_] != ':') return std::nullopt;
            ++p_; ws();
            auto v = value(depth + 1);
            if (!v) return std::nullopt;
            o.set(std::move(*k), std::move(*v));
            ws();
            if (p_ >= t_.size()) return std::nullopt;
            if (t_[p_] == ',') { ++p_; continue; }
            if (t_[p_] == '}') { ++p_; return o; }
            return std::nullopt;
        }
    }
};

void dump_string(std::string& out, const std::string& s) {
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            default:
                if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); out += b; }
                else out.push_back(static_cast<char>(c));
        }
    }
    out.push_back('"');
}

void dump_to(std::string& out, const Json& j) {
    switch (j.type()) {
        case Json::Type::Null: out += "null"; break;
        case Json::Type::Bool: out += j.as_bool() ? "true" : "false"; break;
        case Json::Type::Number:
            if (j.is_integer()) out += std::to_string(j.as_int());
            else {
                char b[40];
                for (int prec = 15; prec <= 17; ++prec) {
                    std::snprintf(b, sizeof b, "%.*g", prec, j.as_double());
                    if (std::strtod(b, nullptr) == j.as_double()) break;
                }
                out += b;
            }
            break;
        case Json::Type::String: dump_string(out, j.as_string()); break;
        case Json::Type::Array:
            out.push_back('[');
            for (size_t i = 0; i < j.size(); ++i) { if (i) out.push_back(','); dump_to(out, j[i]); }
            out.push_back(']');
            break;
        case Json::Type::Object:
            out.push_back('{');
            for (size_t i = 0; i < j.size(); ++i) {
                if (i) out.push_back(',');
                dump_string(out, j.keys()[i]); out.push_back(':'); dump_to(out, j[i]);
            }
            out.push_back('}');
            break;
    }
}

}  // namespace

std::optional<Json> parse_json(std::string_view text, JsonParseOptions opts) { return Parser(text, opts).run(); }

std::string Json::dump() const { std::string out; dump_to(out, *this); return out; }

}  // namespace util
