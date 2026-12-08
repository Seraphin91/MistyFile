#include "json.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace sb::json {
namespace {

constexpr int kMaxDepth = 64;
constexpr size_t kMaxText = 32u * 1024 * 1024;

const Value& nullValue() {
    static const Value v;
    return v;
}

void appendUtf8(std::string& out, uint32_t cp) {
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

class Parser {
public:
    explicit Parser(const std::string& text) : s_(text) {}

    bool run(Value& out, std::string& err) {
        skipSpace();
        if (!value(out, 0)) {
            err = error_ + " (position " + std::to_string(pos_) + ")";
            return false;
        }
        skipSpace();
        if (pos_ != s_.size()) {
            err = "unexpected text after the JSON value (position " + std::to_string(pos_) + ")";
            return false;
        }
        return true;
    }

private:
    bool fail(const char* what) {
        if (error_.empty()) error_ = what;
        return false;
    }

    void skipSpace() {
        while (pos_ < s_.size() && (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\n' || s_[pos_] == '\r')) ++pos_;
    }

    bool literal(const char* word) {
        size_t n = 0;
        while (word[n]) ++n;
        if (s_.compare(pos_, n, word) != 0) return fail("invalid value");
        pos_ += n;
        return true;
    }

    bool value(Value& out, int depth) {
        if (depth > kMaxDepth) return fail("JSON nested too deeply");
        if (pos_ >= s_.size()) return fail("unexpected end of JSON");
        const char c = s_[pos_];
        if (c == '{') return object(out, depth);
        if (c == '[') return array(out, depth);
        if (c == '"') {
            std::string text;
            if (!string(text)) return false;
            out = Value(std::move(text));
            return true;
        }
        if (c == 't') return literal("true") && (out = Value(true), true);
        if (c == 'f') return literal("false") && (out = Value(false), true);
        if (c == 'n') return literal("null") && (out = Value(), true);
        if (c == '-' || (c >= '0' && c <= '9')) return number(out);
        return fail("invalid value");
    }

    bool object(Value& out, int depth) {
        out = Value::object();
        ++pos_;  // {
        skipSpace();
        if (pos_ < s_.size() && s_[pos_] == '}') {
            ++pos_;
            return true;
        }
        for (;;) {
            skipSpace();
            if (pos_ >= s_.size() || s_[pos_] != '"') return fail("object key expected");
            std::string key;
            if (!string(key)) return false;
            skipSpace();
            if (pos_ >= s_.size() || s_[pos_] != ':') return fail("':' expected");
            ++pos_;
            skipSpace();
            Value v;
            if (!value(v, depth + 1)) return false;
            out.set(key, std::move(v));
            skipSpace();
            if (pos_ >= s_.size()) return fail("unexpected end of JSON");
            if (s_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (s_[pos_] == '}') {
                ++pos_;
                return true;
            }
            return fail("',' or '}' expected");
        }
    }

    bool array(Value& out, int depth) {
        out = Value::array();
        ++pos_;  // [
        skipSpace();
        if (pos_ < s_.size() && s_[pos_] == ']') {
            ++pos_;
            return true;
        }
        for (;;) {
            skipSpace();
            Value v;
            if (!value(v, depth + 1)) return false;
            out.push(std::move(v));
            skipSpace();
            if (pos_ >= s_.size()) return fail("unexpected end of JSON");
            if (s_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (s_[pos_] == ']') {
                ++pos_;
                return true;
            }
            return fail("',' or ']' expected");
        }
    }

    bool hex4(uint32_t& out) {
        if (pos_ + 4 > s_.size()) return fail("invalid \\u escape");
        out = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = s_[pos_++];
            out <<= 4;
            if (c >= '0' && c <= '9') out |= static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') out |= static_cast<uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') out |= static_cast<uint32_t>(c - 'A' + 10);
            else return fail("invalid \\u escape");
        }
        return true;
    }

    bool string(std::string& out) {
        ++pos_;  // "
        for (;;) {
            if (pos_ >= s_.size()) return fail("unterminated string");
            const unsigned char c = static_cast<unsigned char>(s_[pos_++]);
            if (c == '"') return true;
            if (c < 0x20) return fail("control character in a string");
            if (c != '\\') {
                out += static_cast<char>(c);
                continue;
            }
            if (pos_ >= s_.size()) return fail("unterminated string");
            const char e = s_[pos_++];
            switch (e) {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u': {
                    uint32_t cp = 0;
                    if (!hex4(cp)) return false;
                    if (cp >= 0xD800 && cp <= 0xDBFF) {
                        // Paire de substitution : le second morceau doit suivre.
                        uint32_t low = 0;
                        if (s_.compare(pos_, 2, "\\u") != 0) return fail("invalid surrogate pair");
                        pos_ += 2;
                        if (!hex4(low) || low < 0xDC00 || low > 0xDFFF) return fail("invalid surrogate pair");
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                    } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                        return fail("invalid surrogate pair");
                    }
                    if (cp == 0) return fail("null character in a string");
                    appendUtf8(out, cp);
                    break;
                }
                default:
                    return fail("invalid escape in a string");
            }
        }
    }

    // Lu à la main : strtod dépend de la langue du système (virgule ou point).
    bool number(Value& out) {
        const size_t start = pos_;
        bool negative = false;
        if (s_[pos_] == '-') {
            negative = true;
            ++pos_;
        }
        auto digit = [&] { return pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9'; };
        if (!digit()) return fail("invalid number");
        double v = 0.0;
        if (s_[pos_] == '0') {
            ++pos_;
        } else {
            while (digit()) v = v * 10.0 + (s_[pos_++] - '0');
        }
        if (pos_ < s_.size() && s_[pos_] == '.') {
            ++pos_;
            if (!digit()) return fail("invalid number");
            double scale = 0.1;
            while (digit()) {
                v += (s_[pos_++] - '0') * scale;
                scale *= 0.1;
            }
        }
        if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
            ++pos_;
            bool negExp = false;
            if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) negExp = s_[pos_++] == '-';
            if (!digit()) return fail("invalid number");
            int exp = 0;
            while (digit()) exp = std::min(exp * 10 + (s_[pos_++] - '0'), 1000);
            v *= std::pow(10.0, negExp ? -exp : exp);
        }
        if (pos_ - start > 64 || !std::isfinite(v)) return fail("invalid number");
        out = Value(negative ? -v : v);
        return true;
    }

    const std::string& s_;
    size_t pos_ = 0;
    std::string error_;
};

}  // namespace

const Value& Value::operator[](const std::string& key) const {
    if (type_ != Type::Object) return nullValue();
    for (const auto& [k, v] : object_) {
        if (k == key) return v;
    }
    return nullValue();
}

const Value& Value::operator[](size_t index) const {
    if (type_ != Type::Array || index >= array_.size()) return nullValue();
    return array_[index];
}

bool Value::has(const std::string& key) const {
    if (type_ != Type::Object) return false;
    for (const auto& member : object_) {
        if (member.first == key) return true;
    }
    return false;
}

std::string Value::str(const std::string& fallback) const { return type_ == Type::String ? string_ : fallback; }

double Value::number(double fallback) const { return type_ == Type::Number ? number_ : fallback; }

long long Value::integer(long long fallback) const {
    if (type_ == Type::Number) {
        if (number_ < -9.0e18 || number_ > 9.0e18) return fallback;
        return static_cast<long long>(number_);
    }
    if (type_ == Type::String && !string_.empty() && string_.size() <= 18) {
        long long v = 0;
        size_t i = string_[0] == '-' ? 1 : 0;
        if (i == string_.size()) return fallback;
        for (; i < string_.size(); ++i) {
            if (string_[i] < '0' || string_[i] > '9') return fallback;
            v = v * 10 + (string_[i] - '0');
        }
        return string_[0] == '-' ? -v : v;
    }
    return fallback;
}

bool Value::boolean(bool fallback) const { return type_ == Type::Bool ? bool_ : fallback; }

Value& Value::set(const std::string& key, Value value) {
    if (type_ != Type::Object) *this = object();
    for (auto& member : object_) {
        if (member.first == key) {
            member.second = std::move(value);
            return member.second;
        }
    }
    object_.emplace_back(key, std::move(value));
    return object_.back().second;
}

void Value::push(Value value) {
    if (type_ != Type::Array) *this = array();
    array_.push_back(std::move(value));
}

std::string quote(const std::string& text) {
    std::string out = "\"";
    for (unsigned char c : text) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out += static_cast<char>(c);
                }
        }
    }
    out += '"';
    return out;
}

void Value::dumpTo(std::string& out, bool pretty, int indent) const {
    auto newline = [&](int level) {
        if (!pretty) return;
        out += '\n';
        out.append(static_cast<size_t>(level) * 2, ' ');
    };
    switch (type_) {
        case Type::Null: out += "null"; break;
        case Type::Bool: out += bool_ ? "true" : "false"; break;
        case Type::Number: {
            char buf[40];
            if (std::floor(number_) == number_ && std::fabs(number_) < 1e15) {
                std::snprintf(buf, sizeof(buf), "%lld", static_cast<long long>(number_));
            } else {
                std::snprintf(buf, sizeof(buf), "%.17g", number_);
                for (char* p = buf; *p; ++p) {
                    if (*p == ',') *p = '.';  // langue du système
                }
            }
            out += buf;
            break;
        }
        case Type::String: out += quote(string_); break;
        case Type::Array:
            out += '[';
            for (size_t i = 0; i < array_.size(); ++i) {
                if (i) out += ',';
                newline(indent + 1);
                array_[i].dumpTo(out, pretty, indent + 1);
            }
            if (!array_.empty()) newline(indent);
            out += ']';
            break;
        case Type::Object:
            out += '{';
            for (size_t i = 0; i < object_.size(); ++i) {
                if (i) out += ',';
                newline(indent + 1);
                out += quote(object_[i].first);
                out += pretty ? ": " : ":";
                object_[i].second.dumpTo(out, pretty, indent + 1);
            }
            if (!object_.empty()) newline(indent);
            out += '}';
            break;
    }
}

std::string Value::dump(bool pretty) const {
    std::string out;
    dumpTo(out, pretty, 0);
    if (pretty) out += '\n';
    return out;
}

bool parse(const std::string& text, Value& out, std::string& err) {
    out = Value();
    if (text.size() > kMaxText) {
        err = "JSON too large";
        return false;
    }
    Parser p(text);
    return p.run(out, err);
}

}  // namespace sb::json
