#include "network/BoundedJson.h"

#include <cmath>
#include <cstdlib>
#include <cstring>

namespace BoundedJson {
namespace {
int hexDigit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// Used only for already validated strings. Decoding streams one byte at a time
// and needs four scratch bytes, rather than a document-sized decoded buffer.
class DecodedString {
public:
    DecodedString(const char* text, uint16_t start, uint16_t end)
        : _text(text), _position(start), _end(end) {}

    bool next(uint8_t& byte)
    {
        if (_pendingPosition < _pendingSize) {
            byte = _pending[_pendingPosition++];
            return true;
        }
        if (_position >= _end) return false;
        byte = static_cast<uint8_t>(_text[_position++]);
        if (byte != '\\') return true;
        const char escape = _text[_position++];
        switch (escape) {
            case '"': byte = '"'; return true;
            case '\\': byte = '\\'; return true;
            case '/': byte = '/'; return true;
            case 'b': byte = '\b'; return true;
            case 'f': byte = '\f'; return true;
            case 'n': byte = '\n'; return true;
            case 'r': byte = '\r'; return true;
            case 't': byte = '\t'; return true;
            default: break; // Validated \u escape.
        }
        uint32_t codepoint = readHex();
        if (codepoint >= 0xD800 && codepoint <= 0xDBFF) {
            _position += 2; // The validated second \u.
            codepoint = 0x10000 + ((codepoint - 0xD800) << 10) + (readHex() - 0xDC00);
        }
        _pendingPosition = 0;
        if (codepoint < 0x80) {
            _pending[0] = static_cast<uint8_t>(codepoint); _pendingSize = 1;
        } else if (codepoint < 0x800) {
            _pending[0] = 0xC0 | (codepoint >> 6);
            _pending[1] = 0x80 | (codepoint & 0x3F); _pendingSize = 2;
        } else if (codepoint < 0x10000) {
            _pending[0] = 0xE0 | (codepoint >> 12);
            _pending[1] = 0x80 | ((codepoint >> 6) & 0x3F);
            _pending[2] = 0x80 | (codepoint & 0x3F); _pendingSize = 3;
        } else {
            _pending[0] = 0xF0 | (codepoint >> 18);
            _pending[1] = 0x80 | ((codepoint >> 12) & 0x3F);
            _pending[2] = 0x80 | ((codepoint >> 6) & 0x3F);
            _pending[3] = 0x80 | (codepoint & 0x3F); _pendingSize = 4;
        }
        byte = _pending[_pendingPosition++];
        return true;
    }

private:
    uint32_t readHex()
    {
        uint32_t value = 0;
        for (uint8_t i = 0; i < 4; ++i) value = value * 16 + hexDigit(_text[_position++]);
        return value;
    }
    const char* _text;
    uint16_t _position, _end;
    uint8_t _pending[4] = {};
    uint8_t _pendingPosition = 0, _pendingSize = 0;
};
}

bool Document::fail(const char* error)
{
    _error = error;
    return false;
}

void Document::skipWhitespace()
{
    while (_position < _length && (_text[_position] == ' ' || _text[_position] == '\t' ||
           _text[_position] == '\r' || _text[_position] == '\n')) ++_position;
}

bool Document::addToken(Type type, uint16_t start, uint16_t& index)
{
    if (_count == MAX_TOKENS) return fail("too many JSON values");
    index = _count++;
    _tokens[index] = {start, start, _count, type};
    return true;
}

bool Document::parse(const char* text, size_t length, size_t maximumBytes)
{
    _valid = false;
    _count = 0;
    _position = 0;
    _error = "invalid JSON";
    if (!text || length > MAX_BYTES || length > maximumBytes) return fail("JSON size limit");
    _text = text;
    _length = static_cast<uint16_t>(length);
    skipWhitespace();
    if (!parseValue(0)) return false;
    skipWhitespace();
    if (_position != _length) return fail("trailing JSON data");
    _valid = true;
    _error = "";
    return true;
}

bool Document::parseValue(uint8_t depth)
{
    skipWhitespace();
    if (_position >= _length) return fail("missing JSON value");
    switch (_text[_position]) {
        case '{':
            if (depth >= MAX_DEPTH) return fail("JSON depth limit");
            return parseObject(depth + 1);
        case '[':
            if (depth >= MAX_DEPTH) return fail("JSON depth limit");
            return parseArray(depth + 1);
        case '"': { uint16_t index; return parseString(index); }
        case 't': return parseLiteral("true", Type::TRUE_VALUE);
        case 'f': return parseLiteral("false", Type::FALSE_VALUE);
        case 'n': return parseLiteral("null", Type::NULL_VALUE);
        default: return parseNumber();
    }
}

bool Document::parseObject(uint8_t depth)
{
    uint16_t object;
    if (!addToken(Type::OBJECT, _position++, object)) return false;
    skipWhitespace();
    if (_position < _length && _text[_position] == '}') {
        ++_position;
    } else {
        for (;;) {
            uint16_t key;
            if (!parseString(key)) return false;
            for (uint16_t prior = object + 1; prior < key; prior = _tokens[prior + 1].next) {
                if (sameString(prior, key)) return fail("duplicate JSON key");
            }
            skipWhitespace();
            if (_position >= _length || _text[_position++] != ':') return fail("missing JSON colon");
            if (!parseValue(depth)) return false;
            skipWhitespace();
            if (_position >= _length) return fail("unterminated JSON object");
            const char separator = _text[_position++];
            if (separator == '}') break;
            if (separator != ',') return fail("missing JSON object separator");
            skipWhitespace();
        }
    }
    _tokens[object].end = _position;
    _tokens[object].next = _count;
    return true;
}

bool Document::parseArray(uint8_t depth)
{
    uint16_t array;
    if (!addToken(Type::ARRAY, _position++, array)) return false;
    skipWhitespace();
    if (_position < _length && _text[_position] == ']') {
        ++_position;
    } else {
        for (;;) {
            if (!parseValue(depth)) return false;
            skipWhitespace();
            if (_position >= _length) return fail("unterminated JSON array");
            const char separator = _text[_position++];
            if (separator == ']') break;
            if (separator != ',') return fail("missing JSON array separator");
        }
    }
    _tokens[array].end = _position;
    _tokens[array].next = _count;
    return true;
}

bool Document::readHex4(uint16_t& value)
{
    if (_length - _position < 4) return fail("incomplete Unicode escape");
    value = 0;
    for (uint8_t i = 0; i < 4; ++i) {
        const int digit = hexDigit(_text[_position++]);
        if (digit < 0) return fail("invalid Unicode escape");
        value = static_cast<uint16_t>(value * 16 + digit);
    }
    return true;
}

bool Document::consumeUtf8()
{
    const uint8_t first = static_cast<uint8_t>(_text[_position++]);
    uint8_t remaining;
    uint32_t value, minimum;
    if (first >= 0xC2 && first <= 0xDF) { remaining = 1; value = first & 0x1F; minimum = 0x80; }
    else if (first >= 0xE0 && first <= 0xEF) { remaining = 2; value = first & 0x0F; minimum = 0x800; }
    else if (first >= 0xF0 && first <= 0xF4) { remaining = 3; value = first & 0x07; minimum = 0x10000; }
    else return fail("invalid UTF-8");
    if (_length - _position < remaining) return fail("incomplete UTF-8");
    while (remaining--) {
        const uint8_t byte = static_cast<uint8_t>(_text[_position++]);
        if ((byte & 0xC0) != 0x80) return fail("invalid UTF-8 continuation");
        value = (value << 6) | (byte & 0x3F);
    }
    return (value >= minimum && value <= 0x10FFFF && !(value >= 0xD800 && value <= 0xDFFF)) ||
        fail("invalid UTF-8 codepoint");
}

bool Document::parseString(uint16_t& index)
{
    if (_position >= _length || _text[_position++] != '"') return fail("missing JSON string");
    if (!addToken(Type::STRING, _position, index)) return false;
    while (_position < _length) {
        const uint8_t byte = static_cast<uint8_t>(_text[_position]);
        if (byte == '"') {
            _tokens[index].end = _position++;
            return true;
        }
        if (byte < 0x20) return fail("unescaped JSON control character");
        if (byte >= 0x80) {
            if (!consumeUtf8()) return false;
            continue;
        }
        ++_position;
        if (byte != '\\') continue;
        if (_position >= _length) return fail("incomplete JSON escape");
        const char escape = _text[_position++];
        if (escape == '"' || escape == '\\' || escape == '/' || escape == 'b' ||
            escape == 'f' || escape == 'n' || escape == 'r' || escape == 't') continue;
        if (escape != 'u') return fail("invalid JSON escape");
        uint16_t unicode;
        if (!readHex4(unicode)) return false;
        if (unicode >= 0xDC00 && unicode <= 0xDFFF) return fail("unpaired Unicode surrogate");
        if (unicode < 0xD800 || unicode > 0xDBFF) continue;
        if (_length - _position < 6 || _text[_position++] != '\\' || _text[_position++] != 'u')
            return fail("unpaired Unicode surrogate");
        if (!readHex4(unicode)) return false;
        if (unicode < 0xDC00 || unicode > 0xDFFF) return fail("unpaired Unicode surrogate");
    }
    return fail("unterminated JSON string");
}

bool Document::parseNumber()
{
    const uint16_t start = _position;
    if (_text[_position] == '-') ++_position;
    if (_position >= _length) return fail("missing JSON number");
    if (_text[_position] == '0') {
        ++_position;
    } else {
        if (_text[_position] < '1' || _text[_position] > '9') return fail("invalid JSON number");
        do { ++_position; } while (_position < _length && _text[_position] >= '0' && _text[_position] <= '9');
    }
    if (_position < _length && _text[_position] == '.') {
        ++_position;
        const uint16_t firstDigit = _position;
        while (_position < _length && _text[_position] >= '0' && _text[_position] <= '9') ++_position;
        if (_position == firstDigit) return fail("invalid JSON fraction");
    }
    if (_position < _length && (_text[_position] == 'e' || _text[_position] == 'E')) {
        ++_position;
        if (_position < _length && (_text[_position] == '+' || _text[_position] == '-')) ++_position;
        const uint16_t firstDigit = _position;
        while (_position < _length && _text[_position] >= '0' && _text[_position] <= '9') ++_position;
        if (_position == firstDigit) return fail("invalid JSON exponent");
    }
    uint16_t index;
    if (!addToken(Type::NUMBER, start, index)) return false;
    _tokens[index].end = _position;
    return true;
}

bool Document::parseLiteral(const char* text, Type type)
{
    const size_t length = std::strlen(text);
    if (static_cast<size_t>(_length - _position) < length || std::memcmp(_text + _position, text, length) != 0)
        return fail("invalid JSON literal");
    uint16_t index;
    if (!addToken(type, _position, index)) return false;
    _position += length;
    _tokens[index].end = _position;
    return true;
}

bool Document::sameString(uint16_t left, uint16_t right) const
{
    DecodedString a(_text, _tokens[left].start, _tokens[left].end);
    DecodedString b(_text, _tokens[right].start, _tokens[right].end);
    uint8_t x = 0, y = 0;
    for (;;) {
        const bool hasA = a.next(x), hasB = b.next(y);
        if (hasA != hasB) return false;
        if (!hasA) return true;
        if (x != y) return false;
    }
}

bool Document::stringEquals(uint16_t index, const char* text) const
{
    DecodedString string(_text, _tokens[index].start, _tokens[index].end);
    uint8_t byte;
    size_t i = 0;
    while (string.next(byte)) {
        if (text[i] == '\0' || byte != static_cast<uint8_t>(text[i++])) return false;
    }
    return text[i] == '\0';
}

Value Document::root() const { return _valid ? Value(this, 0) : Value(); }

bool Document::containsKey(const char* key) const
{
    if (!_valid) return false;
    for (uint16_t i = 0; i < _count; ++i) {
        if (_tokens[i].type == Type::OBJECT && Value(this, i).member(key).exists()) return true;
    }
    return false;
}

bool Value::exists() const { return _document && _document->_valid && _token < _document->_count; }
bool Value::isObject() const { return exists() && _document->_tokens[_token].type == Document::Type::OBJECT; }
bool Value::isArray() const { return exists() && _document->_tokens[_token].type == Document::Type::ARRAY; }
bool Value::isString() const { return exists() && _document->_tokens[_token].type == Document::Type::STRING; }
bool Value::isNull() const { return exists() && _document->_tokens[_token].type == Document::Type::NULL_VALUE; }

Value Value::member(const char* key) const
{
    if (!isObject()) return Value();
    for (uint16_t i = _token + 1; i < _document->_tokens[_token].next; i = _document->_tokens[i + 1].next) {
        if (_document->stringEquals(i, key)) return Value(_document, i + 1);
    }
    return Value();
}

Value Value::element(size_t index) const
{
    if (!isArray()) return Value();
    uint16_t i = _token + 1;
    while (i < _document->_tokens[_token].next) {
        if (index-- == 0) return Value(_document, i);
        i = _document->_tokens[i].next;
    }
    return Value();
}

bool Value::boolean(bool& result) const
{
    if (!exists()) return false;
    const auto type = _document->_tokens[_token].type;
    if (type != Document::Type::TRUE_VALUE && type != Document::Type::FALSE_VALUE) return false;
    result = type == Document::Type::TRUE_VALUE;
    return true;
}

bool Value::number(double& result) const
{
    if (!exists() || _document->_tokens[_token].type != Document::Type::NUMBER) return false;
    const auto& token = _document->_tokens[_token];
    const size_t length = token.end - token.start;
    // A JSON number may use the entire bounded document (for example a long
    // finite fractional representation). Schema extraction happens after parse
    // recursion has returned, so this fixed scratch space does not accumulate
    // with the parser's nesting stack. Do not impose an extra lexical limit.
    char text[Document::MAX_BYTES + 1];
    if (length >= sizeof(text)) return false;
    std::memcpy(text, _document->_text + token.start, length);
    text[length] = '\0';
    char* end = nullptr;
    const double value = std::strtod(text, &end);
    if (end != text + length || !std::isfinite(value)) return false;
    result = value;
    return true;
}

bool Value::unsignedInteger(uint32_t& result) const
{
    if (!exists() || _document->_tokens[_token].type != Document::Type::NUMBER) return false;
    const auto& token = _document->_tokens[_token];
    uint32_t value = 0;
    for (uint16_t i = token.start; i < token.end; ++i) {
        const char c = _document->_text[i];
        if (c < '0' || c > '9' || value > (UINT32_MAX - static_cast<uint32_t>(c - '0')) / 10U) return false;
        value = value * 10U + c - '0';
    }
    result = value;
    return true;
}

bool Value::stringEquals(const char* text) const
{
    return exists() && _document->_tokens[_token].type == Document::Type::STRING &&
        _document->stringEquals(_token, text);
}

bool Value::copyString(char* output, size_t capacity) const
{
    if (!output || capacity == 0) return false;
    output[0] = '\0';
    if (!exists() || _document->_tokens[_token].type != Document::Type::STRING) return false;
    const auto& token = _document->_tokens[_token];
    DecodedString string(_document->_text, token.start, token.end);
    size_t size = 0;
    uint8_t byte;
    while (string.next(byte)) {
        if (byte == 0 || size + 1 >= capacity) { output[0] = '\0'; return false; }
        output[size++] = static_cast<char>(byte);
    }
    output[size] = '\0';
    return true;
}

} // namespace BoundedJson
