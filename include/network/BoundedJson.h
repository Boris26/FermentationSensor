#pragma once

#include <stddef.h>
#include <stdint.h>

// A complete, allocation-free JSON document view. The input must remain alive
// and unchanged while values are used. Object keys are compared after decoding
// escapes; duplicates are rejected within each object, including escaped aliases.
namespace BoundedJson {

class Document;

class Value {
public:
    Value() = default;
    bool exists() const;
    bool isObject() const;
    bool isArray() const;
    bool isString() const;
    bool isNull() const;
    Value member(const char* key) const;
    Value element(size_t index) const;
    bool boolean(bool& result) const;
    bool number(double& result) const;
    bool unsignedInteger(uint32_t& result) const;
    bool stringEquals(const char* text) const;
    // Embedded NUL is valid JSON but cannot be represented by this C-string API.
    bool copyString(char* output, size_t capacity) const;

private:
    friend class Document;
    Value(const Document* document, uint16_t token) : _document(document), _token(token) {}
    const Document* _document = nullptr;
    uint16_t _token = 0;
};

class Document {
public:
    static constexpr size_t MAX_BYTES = 2048;
    static constexpr uint16_t MAX_TOKENS = 128;
    static constexpr uint8_t MAX_DEPTH = 8;

    bool parse(const char* text, size_t length, size_t maximumBytes = MAX_BYTES);
    Value root() const;
    const char* error() const { return _error; }
    uint16_t tokenCount() const { return _valid ? _count : 0; }
    // Searches actual object keys at any depth, never substrings of values.
    bool containsKey(const char* key) const;

private:
    friend class Value;
    enum class Type : uint8_t { OBJECT, ARRAY, STRING, NUMBER, TRUE_VALUE, FALSE_VALUE, NULL_VALUE };
    struct Token {
        uint16_t start;
        uint16_t end;
        uint16_t next;
        Type type;
    };

    bool fail(const char* error);
    void skipWhitespace();
    bool addToken(Type type, uint16_t start, uint16_t& index);
    bool parseValue(uint8_t depth);
    bool parseObject(uint8_t depth);
    bool parseArray(uint8_t depth);
    bool parseString(uint16_t& index);
    bool parseNumber();
    bool parseLiteral(const char* text, Type type);
    bool readHex4(uint16_t& value);
    bool consumeUtf8();
    bool sameString(uint16_t left, uint16_t right) const;
    bool stringEquals(uint16_t index, const char* text) const;

    Token _tokens[MAX_TOKENS];
    const char* _text = nullptr;
    const char* _error = "not parsed";
    uint16_t _length = 0;
    uint16_t _position = 0;
    uint16_t _count = 0;
    bool _valid = false;
};

} // namespace BoundedJson
