#pragma once

#include <string>
#include <vector>
#include <map>
#include <memory>
#include <variant>
#include <string_view>
#include <optional>

namespace Wincast::Util {

enum class JsonType {
    Null,
    Boolean,
    Number,
    String,
    Array,
    Object
};

class JsonValue {
public:
    using ArrayType = std::vector<JsonValue>;
    using ObjectType = std::map<std::string, JsonValue>;

    JsonValue();
    JsonValue(std::nullptr_t);
    JsonValue(bool b);
    JsonValue(int n);
    JsonValue(long long n);
    JsonValue(double d);
    JsonValue(const char* s);
    JsonValue(std::string s);
    JsonValue(std::string_view s);
    JsonValue(ArrayType arr);
    JsonValue(ObjectType obj);

    JsonType type() const;

    bool is_null() const;
    bool is_bool() const;
    bool is_number() const;
    bool is_string() const;
    bool is_array() const;
    bool is_object() const;

    bool as_bool(bool defaultVal = false) const;
    double as_double(double defaultVal = 0.0) const;
    int as_int(int defaultVal = 0) const;
    long long as_int64(long long defaultVal = 0) const;
    const std::string& as_string(const std::string& defaultVal = "") const;

    const ArrayType& as_array() const;
    ArrayType& as_array();

    const ObjectType& as_object() const;
    ObjectType& as_object();

    bool contains(std::string_view key) const;
    const JsonValue& operator[](std::string_view key) const;
    JsonValue& operator[](std::string_view key);
    const JsonValue& operator[](size_t idx) const;
    JsonValue& operator[](size_t idx);

    size_t size() const;

    std::string serialize(bool pretty = false, int indent = 0) const;
    static std::optional<JsonValue> parse(std::string_view json);

private:
    JsonType m_type = JsonType::Null;
    bool m_boolVal = false;
    double m_numVal = 0.0;
    std::string m_strVal;
    ArrayType m_arrVal;
    ObjectType m_objVal;

    static const JsonValue s_null;
};

} // namespace Wincast::Util
