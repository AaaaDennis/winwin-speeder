// 极简 JSON 解析：只做这个项目需要的子集，无第三方依赖
#pragma once
#include <string>
#include <vector>
#include <map>
#include <cstdlib>
#include <utility>
#include <cstdio>

namespace jsonx {

enum class Type { Null, Bool, Number, String, Array, Object };

struct Value {
    Type t = Type::Null;
    bool b = false;
    double num = 0;
    std::string str;
    std::vector<Value> arr;
    std::vector<std::pair<std::string, Value>> obj;

    const Value* get(const std::string& k) const {
        if (t != Type::Object) return nullptr;
        for (size_t i = 0; i < obj.size(); ++i)
            if (obj[i].first == k) return &obj[i].second;
        return nullptr;
    }
    bool isStr() const { return t == Type::String; }
    bool isArr() const { return t == Type::Array; }
    std::string s(const std::string& k) const {
        const Value* v = get(k);
        return (v && v->t == Type::String) ? v->str : std::string();
    }
    bool boolean(const std::string& k, bool def = false) const {
        const Value* v = get(k);
        if (!v || v->t != Type::Bool) return def;
        return v->b;
    }
    double number(const std::string& k, double def = 0) const {
        const Value* v = get(k);
        return (v && v->t == Type::Number) ? v->num : def;
    }
};

class Parser {
public:
    Parser(std::string text) : s_(std::move(text)), i_(0) {}

    bool parse(Value& out, std::string& err) {
        skipWs();
        if (!parseValue(out, err)) return false;
        skipWs();
        return true;
    }

private:
    std::string s_;
    size_t i_;

    void skipWs() {
        while (i_ < s_.size()) {
            char c = s_[i_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') ++i_;
            else break;
        }
    }
    bool eof() const { return i_ >= s_.size(); }

    static void appendUtf8(std::string& out, unsigned cp) {
        if (cp < 0x80) out += (char)cp;
        else if (cp < 0x800) {
            out += (char)(0xC0 | (cp >> 6));
            out += (char)(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            out += (char)(0xE0 | (cp >> 12));
            out += (char)(0x80 | ((cp >> 6) & 0x3F));
            out += (char)(0x80 | (cp & 0x3F));
        } else {
            out += (char)(0xF0 | (cp >> 18));
            out += (char)(0x80 | ((cp >> 12) & 0x3F));
            out += (char)(0x80 | ((cp >> 6) & 0x3F));
            out += (char)(0x80 | (cp & 0x3F));
        }
    }

    bool parseString(std::string& out, std::string& err) {
        if (eof() || s_[i_] != '"') { err = "expected string"; return false; }
        ++i_;
        out.clear();
        while (i_ < s_.size()) {
            char c = s_[i_++];
            if (c == '"') return true;
            if (c != '\\') { out += c; continue; }
            if (eof()) break;
            char e = s_[i_++];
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
                    if (i_ + 4 > s_.size()) { err = "bad unicode escape"; return false; }
                    unsigned cp = 0;
                    for (int k = 0; k < 4; ++k) {
                        char h = s_[i_++];
                        cp <<= 4;
                        if (h >= '0' && h <= '9') cp |= (unsigned)(h - '0');
                        else if (h >= 'a' && h <= 'f') cp |= (unsigned)(h - 'a' + 10);
                        else if (h >= 'A' && h <= 'F') cp |= (unsigned)(h - 'A' + 10);
                        else { err = "bad unicode hex"; return false; }
                    }
                    appendUtf8(out, cp);
                    break;
                }
                default: out += e; break;
            }
        }
        err = "unterminated string";
        return false;
    }

    bool parseValue(Value& v, std::string& err) {
        if (eof()) { err = "unexpected end"; return false; }
        char c = s_[i_];
        if (c == '{') return parseObject(v, err);
        if (c == '[') return parseArray(v, err);
        if (c == '"') { v.t = Type::String; return parseString(v.str, err); }
        if (c == 't' || c == 'f') {
            if (s_.compare(i_, 4, "true") == 0) { v.t = Type::Bool; v.b = true; i_ += 4; return true; }
            if (s_.compare(i_, 5, "false") == 0) { v.t = Type::Bool; v.b = false; i_ += 5; return true; }
            err = "bad literal";
            return false;
        }
        if (c == 'n') {
            if (s_.compare(i_, 4, "null") == 0) { v.t = Type::Null; i_ += 4; return true; }
            err = "bad literal";
            return false;
        }
        // number
        const char* start = s_.c_str() + i_;
        char* end = nullptr;
        double d = strtod(start, &end);
        if (end == start) { err = "bad number at offset " + std::to_string(i_); return false; }
        i_ += (size_t)(end - start);
        v.t = Type::Number;
        v.num = d;
        return true;
    }

    bool parseArray(Value& v, std::string& err) {
        v.t = Type::Array;
        ++i_;
        skipWs();
        if (!eof() && s_[i_] == ']') { ++i_; return true; }
        while (true) {
            skipWs();
            Value item;
            if (!parseValue(item, err)) return false;
            v.arr.push_back(item);
            skipWs();
            if (eof()) { err = "unterminated array"; return false; }
            if (s_[i_] == ',') { ++i_; continue; }
            if (s_[i_] == ']') { ++i_; return true; }
            err = "expected , or ]";
            return false;
        }
    }

    bool parseObject(Value& v, std::string& err) {
        v.t = Type::Object;
        ++i_;
        skipWs();
        if (!eof() && s_[i_] == '}') { ++i_; return true; }
        while (true) {
            skipWs();
            std::string key;
            if (!parseString(key, err)) return false;
            skipWs();
            if (eof() || s_[i_] != ':') { err = "expected :"; return false; }
            ++i_;
            skipWs();
            Value val;
            if (!parseValue(val, err)) return false;
            v.obj.push_back(std::make_pair(key, val));
            skipWs();
            if (eof()) { err = "unterminated object"; return false; }
            if (s_[i_] == ',') { ++i_; continue; }
            if (s_[i_] == '}') { ++i_; return true; }
            err = "expected , or }";
            return false;
        }
    }
};

} // namespace jsonx

