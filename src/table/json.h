#pragma once

// Just enough JSON for the table protocol: building messages, and reading
// the flat objects a client sends back ({"type":"action","action":"raise","to":600}).

#include <cstdlib>
#include <cstdio>
#include <string>

namespace poker {

class JsonWriter {
public:
    JsonWriter& begin_object() { return open('{'); }
    JsonWriter& end_object() { return close('}'); }
    JsonWriter& begin_array() { return open('['); }
    JsonWriter& end_array() { return close(']'); }
    JsonWriter& key(const std::string& name) {
        comma();
        text_ += '"' + name + "\":";
        fresh_ = true;
        return *this;
    }
    JsonWriter& value(const std::string& s) {
        comma();
        text_ += '"';
        for (const char c : s) {
            if (c == '"' || c == '\\') text_ += '\\';
            text_ += c;
        }
        text_ += '"';
        return *this;
    }
    JsonWriter& value(const char* s) { return value(std::string(s)); }
    JsonWriter& value(long long n) { comma(); text_ += std::to_string(n); return *this; }
    JsonWriter& value(int n) { return value(static_cast<long long>(n)); }
    JsonWriter& value(unsigned long long n) { comma(); text_ += std::to_string(n); return *this; }
    JsonWriter& value(double d) {
        comma();
        char buffer[32];
        std::snprintf(buffer, sizeof buffer, "%.6g", d);
        text_ += buffer;
        return *this;
    }
    // Policy probabilities need more than the compact six-digit UI format.
    JsonWriter& value_precise(double d) {
        comma();
        char buffer[32];
        std::snprintf(buffer, sizeof buffer, "%.17g", d);
        text_ += buffer;
        return *this;
    }
    JsonWriter& value(bool b) { comma(); text_ += b ? "true" : "false"; return *this; }
    const std::string& str() const { return text_; }

private:
    JsonWriter& open(char c) { comma(); text_ += c; fresh_ = true; return *this; }
    JsonWriter& close(char c) { text_ += c; fresh_ = false; return *this; }
    void comma() {
        if (!fresh_ && !text_.empty()) text_ += ',';
        fresh_ = false;
    }
    std::string text_;
    bool fresh_ = true;
};

// The value of a top-level key in a flat JSON object, as text (a string's
// contents, or a number or literal as written). Empty when absent.
inline std::string json_field(const std::string& object, const std::string& key) {
    const std::string needle = '"' + key + '"';
    size_t at = object.find(needle);
    if (at == std::string::npos) return "";
    at = object.find(':', at + needle.size());
    if (at == std::string::npos) return "";
    ++at;
    while (at < object.size() && (object[at] == ' ' || object[at] == '\t')) ++at;
    if (at < object.size() && object[at] == '"') {
        const size_t end = object.find('"', at + 1);
        return end == std::string::npos ? "" : object.substr(at + 1, end - at - 1);
    }
    size_t end = at;
    while (end < object.size() && object[end] != ',' && object[end] != '}' && object[end] != ' ') ++end;
    return object.substr(at, end - at);
}

}  // namespace poker
