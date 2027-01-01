#pragma once

#include <cctype>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace minijson {

struct Value {
    enum class Type { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool b = false;
    double n = 0.0;
    std::string s;
    std::vector<Value> a;
    std::map<std::string, Value> o;

    Value() = default;
    Value(std::nullptr_t) : type(Type::Null) {}
    Value(bool v) : type(Type::Bool), b(v) {}
    Value(int v) : type(Type::Number), n(static_cast<double>(v)) {}
    Value(int64_t v) : type(Type::Number), n(static_cast<double>(v)) {}
    Value(double v) : type(Type::Number), n(v) {}
    Value(const char* v) : type(Type::String), s(v ? v : "") {}
    Value(std::string v) : type(Type::String), s(std::move(v)) {}

    static Value array() { Value v; v.type = Type::Array; return v; }
    static Value object() { Value v; v.type = Type::Object; return v; }

    bool is_null() const { return type == Type::Null; }
    bool is_bool() const { return type == Type::Bool; }
    bool is_number() const { return type == Type::Number; }
    bool is_string() const { return type == Type::String; }
    bool is_array() const { return type == Type::Array; }
    bool is_object() const { return type == Type::Object; }

    bool has(const std::string& k) const {
        return type == Type::Object && o.find(k) != o.end();
    }

    const Value& get(const std::string& k) const {
        static const Value kNull;
        if (type != Type::Object) return kNull;
        auto it = o.find(k);
        return it == o.end() ? kNull : it->second;
    }

    std::string str(const std::string& k, const std::string& def = "") const {
        const auto& v = get(k);
        return v.is_string() ? v.s : def;
    }

    int integer(const std::string& k, int def = 0) const {
        const auto& v = get(k);
        if (v.is_number()) return static_cast<int>(std::llround(v.n));
        if (v.is_bool()) return v.b ? 1 : 0;
        if (v.is_string()) {
            try { return std::stoi(v.s); } catch (...) {}
        }
        return def;
    }

    double num(const std::string& k, double def = 0.0) const {
        const auto& v = get(k);
        if (v.is_number()) return v.n;
        if (v.is_string()) {
            try { return std::stod(v.s); } catch (...) {}
        }
        return def;
    }

    bool boolean(const std::string& k, bool def = false) const {
        const auto& v = get(k);
        if (v.is_bool()) return v.b;
        if (v.is_number()) return v.n != 0.0;
        return def;
    }

    Value& operator[](const std::string& k) {
        if (type != Type::Object) { type = Type::Object; o.clear(); }
        return o[k];
    }

    void push_back(Value v) {
        if (type != Type::Array) { type = Type::Array; a.clear(); }
        a.push_back(std::move(v));
    }
};

class Parser {
public:
    explicit Parser(const std::string& input) : in_(input), pos_(0) {}

    bool parse(Value& out) {
        skip_ws();
        if (!parse_value(out)) return false;
        skip_ws();
        return pos_ == in_.size();
    }

private:
    const std::string& in_;
    size_t pos_;

    void skip_ws() {
        while (pos_ < in_.size()) {
            unsigned char c = static_cast<unsigned char>(in_[pos_]);
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                ++pos_;
            } else {
                break;
            }
        }
    }

    bool parse_value(Value& out) {
        skip_ws();
        if (pos_ >= in_.size()) return false;
        char c = in_[pos_];
        if (c == '{') return parse_object(out);
        if (c == '[') return parse_array(out);
        if (c == '"') {
            out = Value();
            out.type = Value::Type::String;
            return parse_string(out.s);
        }
        if (c == 't') {
            if (in_.compare(pos_, 4, "true") == 0) { pos_ += 4; out = Value(true); return true; }
            return false;
        }
        if (c == 'f') {
            if (in_.compare(pos_, 5, "false") == 0) { pos_ += 5; out = Value(false); return true; }
            return false;
        }
        if (c == 'n') {
            if (in_.compare(pos_, 4, "null") == 0) { pos_ += 4; out = Value(nullptr); return true; }
            return false;
        }
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
            return parse_number(out);
        }
        return false;
    }

    bool parse_object(Value& out) {
        ++pos_; // '{'
        out = Value::object();
        skip_ws();
        if (pos_ < in_.size() && in_[pos_] == '}') { ++pos_; return true; }
        while (pos_ < in_.size()) {
            skip_ws();
            if (pos_ >= in_.size() || in_[pos_] != '"') return false;
            std::string key;
            if (!parse_string(key)) return false;
            skip_ws();
            if (pos_ >= in_.size() || in_[pos_] != ':') return false;
            ++pos_;
            Value val;
            if (!parse_value(val)) return false;
            out.o.emplace(std::move(key), std::move(val));
            skip_ws();
            if (pos_ < in_.size() && in_[pos_] == ',') { ++pos_; continue; }
            if (pos_ < in_.size() && in_[pos_] == '}') { ++pos_; return true; }
            return false;
        }
        return false;
    }

    bool parse_array(Value& out) {
        ++pos_; // '['
        out = Value::array();
        skip_ws();
        if (pos_ < in_.size() && in_[pos_] == ']') { ++pos_; return true; }
        while (pos_ < in_.size()) {
            Value val;
            if (!parse_value(val)) return false;
            out.a.push_back(std::move(val));
            skip_ws();
            if (pos_ < in_.size() && in_[pos_] == ',') { ++pos_; continue; }
            if (pos_ < in_.size() && in_[pos_] == ']') { ++pos_; return true; }
            return false;
        }
        return false;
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

    bool parse_hex4(uint32_t& out) {
        if (pos_ + 4 > in_.size()) return false;
        out = 0;
        for (int i = 0; i < 4; ++i) {
            char c = in_[pos_++];
            out <<= 4;
            if (c >= '0' && c <= '9') out |= (c - '0');
            else if (c >= 'a' && c <= 'f') out |= (c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') out |= (c - 'A' + 10);
            else return false;
        }
        return true;
    }

    bool parse_string(std::string& out) {
        ++pos_; // '"'
        out.clear();
        while (pos_ < in_.size()) {
            char c = in_[pos_++];
            if (c == '"') return true;
            if (c == '\\') {
                if (pos_ >= in_.size()) return false;
                char esc = in_[pos_++];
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
                        uint32_t cp = 0;
                        if (!parse_hex4(cp)) return false;
                        if (cp >= 0xD800 && cp <= 0xDBFF && pos_ + 2 <= in_.size() && in_[pos_] == '\\' && in_[pos_ + 1] == 'u') {
                            pos_ += 2;
                            uint32_t low = 0;
                            if (!parse_hex4(low)) return false;
                            cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                        }
                        append_utf8(out, cp);
                        break;
                    }
                    default: out.push_back(esc); break;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    bool parse_number(Value& out) {
        size_t start = pos_;
        if (in_[pos_] == '-') ++pos_;
        while (pos_ < in_.size() && std::isdigit(static_cast<unsigned char>(in_[pos_]))) ++pos_;
        if (pos_ < in_.size() && in_[pos_] == '.') {
            ++pos_;
            while (pos_ < in_.size() && std::isdigit(static_cast<unsigned char>(in_[pos_]))) ++pos_;
        }
        if (pos_ < in_.size() && (in_[pos_] == 'e' || in_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < in_.size() && (in_[pos_] == '+' || in_[pos_] == '-')) ++pos_;
            while (pos_ < in_.size() && std::isdigit(static_cast<unsigned char>(in_[pos_]))) ++pos_;
        }
        try {
            out = Value(std::stod(in_.substr(start, pos_ - start)));
            return true;
        } catch (...) {
            return false;
        }
    }
};

inline bool parse_string(std::string content, Value& out) {
    // Strip UTF-8 BOM if present
    if (content.size() >= 3 &&
        static_cast<unsigned char>(content[0]) == 0xEF &&
        static_cast<unsigned char>(content[1]) == 0xBB &&
        static_cast<unsigned char>(content[2]) == 0xBF) {
        content.erase(0, 3);
    }
    Parser p(content);
    return p.parse(out);
}

inline bool parse_file(const std::string& path, Value& out) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) return false;
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return parse_string(oss.str(), out);
}

inline void dump_string(const std::string& s, std::ostringstream& oss) {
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
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    oss << buf;
                } else {
                    oss << static_cast<char>(c);
                }
        }
    }
    oss << '"';
}

inline void dump_impl(const Value& v, std::ostringstream& oss) {
    switch (v.type) {
        case Value::Type::Null: oss << "null"; break;
        case Value::Type::Bool: oss << (v.b ? "true" : "false"); break;
        case Value::Type::Number: {
            if (std::floor(v.n) == v.n && std::fabs(v.n) < 1e15) {
                oss << static_cast<int64_t>(v.n);
            } else {
                oss << v.n;
            }
            break;
        }
        case Value::Type::String: dump_string(v.s, oss); break;
        case Value::Type::Array: {
            oss << '[';
            for (size_t i = 0; i < v.a.size(); ++i) {
                if (i) oss << ',';
                dump_impl(v.a[i], oss);
            }
            oss << ']';
            break;
        }
        case Value::Type::Object: {
            oss << '{';
            bool first = true;
            for (const auto& kv : v.o) {
                if (!first) oss << ',';
                first = false;
                dump_string(kv.first, oss);
                oss << ':';
                dump_impl(kv.second, oss);
            }
            oss << '}';
            break;
        }
    }
}

inline std::string dump(const Value& v) {
    std::ostringstream oss;
    dump_impl(v, oss);
    return oss.str();
}

inline bool write_file(const std::string& path, const Value& v) {
    std::ofstream ofs(path, std::ios::binary);
    if (!ofs) return false;
    std::string data = dump(v);
    ofs.write(data.data(), static_cast<std::streamsize>(data.size()));
    return ofs.good();
}

} // namespace minijson
