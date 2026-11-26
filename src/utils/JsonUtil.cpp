#include "utils/JsonUtil.h"
#include <sstream>
#include <iomanip>
#include <cctype>

namespace Wincast::Util {

const JsonValue JsonValue::s_null{};

JsonValue::JsonValue() : m_type(JsonType::Null) {}
JsonValue::JsonValue(std::nullptr_t) : m_type(JsonType::Null) {}
JsonValue::JsonValue(bool b) : m_type(JsonType::Boolean), m_boolVal(b) {}
JsonValue::JsonValue(int n) : m_type(JsonType::Number), m_numVal(static_cast<double>(n)) {}
JsonValue::JsonValue(long long n) : m_type(JsonType::Number), m_numVal(static_cast<double>(n)) {}
JsonValue::JsonValue(double d) : m_type(JsonType::Number), m_numVal(d) {}
JsonValue::JsonValue(const char* s) : m_type(JsonType::String), m_strVal(s ? s : "") {}
JsonValue::JsonValue(std::string s) : m_type(JsonType::String), m_strVal(std::move(s)) {}
JsonValue::JsonValue(std::string_view s) : m_type(JsonType::String), m_strVal(s) {}
JsonValue::JsonValue(ArrayType arr) : m_type(JsonType::Array), m_arrVal(std::move(arr)) {}
JsonValue::JsonValue(ObjectType obj) : m_type(JsonType::Object), m_objVal(std::move(obj)) {}

JsonType JsonValue::type() const { return m_type; }
bool JsonValue::is_null() const { return m_type == JsonType::Null; }
bool JsonValue::is_bool() const { return m_type == JsonType::Boolean; }
bool JsonValue::is_number() const { return m_type == JsonType::Number; }
bool JsonValue::is_string() const { return m_type == JsonType::String; }
bool JsonValue::is_array() const { return m_type == JsonType::Array; }
bool JsonValue::is_object() const { return m_type == JsonType::Object; }

bool JsonValue::as_bool(bool defaultVal) const {
    return is_bool() ? m_boolVal : defaultVal;
}

double JsonValue::as_double(double defaultVal) const {
    return is_number() ? m_numVal : defaultVal;
}

int JsonValue::as_int(int defaultVal) const {
    return is_number() ? static_cast<int>(m_numVal) : defaultVal;
}

long long JsonValue::as_int64(long long defaultVal) const {
    return is_number() ? static_cast<long long>(m_numVal) : defaultVal;
}

const std::string& JsonValue::as_string(const std::string& defaultVal) const {
    return is_string() ? m_strVal : defaultVal;
}

const JsonValue::ArrayType& JsonValue::as_array() const {
    return m_arrVal;
}

JsonValue::ArrayType& JsonValue::as_array() {
    if (!is_array()) {
        m_type = JsonType::Array;
        m_arrVal.clear();
    }
    return m_arrVal;
}

const JsonValue::ObjectType& JsonValue::as_object() const {
    return m_objVal;
}

JsonValue::ObjectType& JsonValue::as_object() {
    if (!is_object()) {
        m_type = JsonType::Object;
        m_objVal.clear();
    }
    return m_objVal;
}

bool JsonValue::contains(std::string_view key) const {
    if (!is_object()) return false;
    return m_objVal.find(std::string(key)) != m_objVal.end();
}

const JsonValue& JsonValue::operator[](std::string_view key) const {
    if (!is_object()) return s_null;
    auto it = m_objVal.find(std::string(key));
    if (it != m_objVal.end()) {
        return it->second;
    }
    return s_null;
}

JsonValue& JsonValue::operator[](std::string_view key) {
    if (!is_object()) {
        m_type = JsonType::Object;
        m_objVal.clear();
    }
    return m_objVal[std::string(key)];
}

const JsonValue& JsonValue::operator[](size_t idx) const {
    if (!is_array() || idx >= m_arrVal.size()) return s_null;
    return m_arrVal[idx];
}

JsonValue& JsonValue::operator[](size_t idx) {
    if (!is_array()) {
        m_type = JsonType::Array;
        m_arrVal.clear();
    }
    if (idx >= m_arrVal.size()) {
        m_arrVal.resize(idx + 1);
    }
    return m_arrVal[idx];
}

size_t JsonValue::size() const {
    if (is_array()) return m_arrVal.size();
    if (is_object()) return m_objVal.size();
    if (is_string()) return m_strVal.size();
    return 0;
}

static std::string EscapeJsonString(const std::string& str) {
    std::string out = "\"";
    for (char c : str) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    char buf[8];
                    snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned char>(c));
                    out += buf;
                } else {
                    out += c;
                }
                break;
        }
    }
    out += "\"";
    return out;
}

std::string JsonValue::serialize(bool pretty, int indent) const {
    std::string ind(indent * 2, ' ');
    std::string indNext((indent + 1) * 2, ' ');

    switch (m_type) {
        case JsonType::Null: return "null";
        case JsonType::Boolean: return m_boolVal ? "true" : "false";
        case JsonType::Number: {
            std::ostringstream ss;
            if (m_numVal == static_cast<long long>(m_numVal)) {
                ss << static_cast<long long>(m_numVal);
            } else {
                ss << std::setprecision(15) << m_numVal;
            }
            return ss.str();
        }
        case JsonType::String: return EscapeJsonString(m_strVal);
        case JsonType::Array: {
            if (m_arrVal.empty()) return "[]";
            std::string out = "[";
            if (pretty) out += "\n";
            for (size_t i = 0; i < m_arrVal.size(); ++i) {
                if (pretty) out += indNext;
                out += m_arrVal[i].serialize(pretty, indent + 1);
                if (i + 1 < m_arrVal.size()) out += ",";
                if (pretty) out += "\n";
                else if (i + 1 < m_arrVal.size()) out += " ";
            }
            if (pretty) out += ind;
            out += "]";
            return out;
        }
        case JsonType::Object: {
            if (m_objVal.empty()) return "{}";
            std::string out = "{";
            if (pretty) out += "\n";
            size_t count = 0;
            for (const auto& [k, v] : m_objVal) {
                if (pretty) out += indNext;
                out += EscapeJsonString(k) + ": " + v.serialize(pretty, indent + 1);
                count++;
                if (count < m_objVal.size()) out += ",";
                if (pretty) out += "\n";
                else if (count < m_objVal.size()) out += " ";
            }
            if (pretty) out += ind;
            out += "}";
            return out;
        }
    }
    return "null";
}

namespace {
    struct JsonParser {
        std::string_view src;
        size_t pos = 0;

        void skipWhitespace() {
            while (pos < src.size() && (src[pos] == ' ' || src[pos] == '\t' || src[pos] == '\n' || src[pos] == '\r')) {
                pos++;
            }
        }

        char peek() {
            skipWhitespace();
            if (pos >= src.size()) return '\0';
            return src[pos];
        }

        char get() {
            skipWhitespace();
            if (pos >= src.size()) return '\0';
            return src[pos++];
        }

        std::optional<std::string> parseString() {
            if (get() != '"') return std::nullopt;
            std::string result;
            while (pos < src.size()) {
                char c = src[pos++];
                if (c == '"') {
                    return result;
                }
                if (c == '\\') {
                    if (pos >= src.size()) return std::nullopt;
                    char esc = src[pos++];
                    switch (esc) {
                        case '"': result += '"'; break;
                        case '\\': result += '\\'; break;
                        case '/': result += '/'; break;
                        case 'b': result += '\b'; break;
                        case 'f': result += '\f'; break;
                        case 'n': result += '\n'; break;
                        case 'r': result += '\r'; break;
                        case 't': result += '\t'; break;
                        case 'u': {
                            if (pos + 4 > src.size()) return std::nullopt;
                            std::string hexStr(src.substr(pos, 4));
                            pos += 4;
                            unsigned int codepoint = 0;
                            try {
                                codepoint = std::stoul(hexStr, nullptr, 16);
                            } catch (...) {
                                return std::nullopt;
                            }
                            if (codepoint <= 0x7F) {
                                result += static_cast<char>(codepoint);
                            } else if (codepoint <= 0x7FF) {
                                result += static_cast<char>(0xC0 | ((codepoint >> 6) & 0x1F));
                                result += static_cast<char>(0x80 | (codepoint & 0x3F));
                            } else {
                                result += static_cast<char>(0xE0 | ((codepoint >> 12) & 0x0F));
                                result += static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F));
                                result += static_cast<char>(0x80 | (codepoint & 0x3F));
                            }
                            break;
                        }
                        default:
                            result += esc;
                            break;
                    }
                } else {
                    result += c;
                }
            }
            return std::nullopt;
        }

        std::optional<JsonValue> parseValue() {
            skipWhitespace();
            if (pos >= src.size()) return std::nullopt;
            char c = peek();

            if (c == '"') {
                auto str = parseString();
                if (!str) return std::nullopt;
                return JsonValue(*str);
            }
            if (c == '{') {
                get(); // consume '{'
                JsonValue::ObjectType obj;
                skipWhitespace();
                if (peek() == '}') {
                    get();
                    return JsonValue(obj);
                }
                while (pos < src.size()) {
                    skipWhitespace();
                    if (peek() != '"') return std::nullopt;
                    auto key = parseString();
                    if (!key) return std::nullopt;
                    skipWhitespace();
                    if (get() != ':') return std::nullopt;
                    auto val = parseValue();
                    if (!val) return std::nullopt;
                    obj[*key] = std::move(*val);
                    skipWhitespace();
                    char next = get();
                    if (next == '}') return JsonValue(obj);
                    if (next != ',') return std::nullopt;
                }
                return std::nullopt;
            }
            if (c == '[') {
                get(); // consume '['
                JsonValue::ArrayType arr;
                skipWhitespace();
                if (peek() == ']') {
                    get();
                    return JsonValue(arr);
                }
                while (pos < src.size()) {
                    auto val = parseValue();
                    if (!val) return std::nullopt;
                    arr.push_back(std::move(*val));
                    skipWhitespace();
                    char next = get();
                    if (next == ']') return JsonValue(arr);
                    if (next != ',') return std::nullopt;
                }
                return std::nullopt;
            }
            if (c == 't' || c == 'f') {
                if (src.substr(pos, 4) == "true") {
                    pos += 4;
                    return JsonValue(true);
                }
                if (src.substr(pos, 5) == "false") {
                    pos += 5;
                    return JsonValue(false);
                }
                return std::nullopt;
            }
            if (c == 'n') {
                if (src.substr(pos, 4) == "null") {
                    pos += 4;
                    return JsonValue(nullptr);
                }
                return std::nullopt;
            }
            if (c == '-' || (c >= '0' && c <= '9')) {
                size_t start = pos;
                if (src[pos] == '-') pos++;
                while (pos < src.size() && (std::isdigit(static_cast<unsigned char>(src[pos])))) {
                    pos++;
                }
                if (pos < src.size() && src[pos] == '.') {
                    pos++;
                    while (pos < src.size() && (std::isdigit(static_cast<unsigned char>(src[pos])))) {
                        pos++;
                    }
                }
                if (pos < src.size() && (src[pos] == 'e' || src[pos] == 'E')) {
                    pos++;
                    if (pos < src.size() && (src[pos] == '+' || src[pos] == '-')) pos++;
                    while (pos < src.size() && (std::isdigit(static_cast<unsigned char>(src[pos])))) {
                        pos++;
                    }
                }
                std::string numStr(src.substr(start, pos - start));
                try {
                    double val = std::stod(numStr);
                    return JsonValue(val);
                } catch (...) {
                    return std::nullopt;
                }
            }

            return std::nullopt;
        }
    };
}

std::optional<JsonValue> JsonValue::parse(std::string_view json) {
    JsonParser parser{json, 0};
    auto val = parser.parseValue();
    if (!val) return std::nullopt;
    parser.skipWhitespace();
    return val;
}

} // namespace Wincast::Util
