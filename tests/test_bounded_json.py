"""Behavioral tests for the allocation-free, complete bounded JSON parser."""
from pathlib import Path
import json
import random
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
HARNESS = r'''
#include "network/BoundedJson.h"
#include <cassert>
#include <iostream>
#include <string>
#include <cstring>
using namespace BoundedJson;
int main(int argc, char** argv) {
    assert(argc == 2);
    const std::string mode = argv[1];
    Document document;
    if (mode == "accept") {
        std::string input((std::istreambuf_iterator<char>(std::cin)),std::istreambuf_iterator<char>());
        std::cout << (document.parse(input.data(),input.size()) ? "valid" : "invalid");
    } else if (mode == "views") {
        const char* text=R"({"nested":{"sequence":42,"name":"inner"},"sequence":0,"name":"outer","flag":true,"null":null,"arr":[1,{"v":2},false]})";
        assert(document.parse(text,std::strlen(text)));
        auto root=document.root();
        uint32_t sequence=99;
        assert(root.member("sequence").unsignedInteger(sequence) && sequence==0);
        assert(root.member("nested").member("sequence").unsignedInteger(sequence) && sequence==42);
        assert(root.member("name").stringEquals("outer"));
        assert(!root.member("missing").exists());
        assert(root.member("null").isNull());
        bool flag=false;
        assert(root.member("flag").boolean(flag) && flag);
        double number=0;
        assert(root.member("arr").isArray());
        assert(root.member("arr").element(1).member("v").number(number) && number==2);
        assert(root.member("arr").element(2).boolean(flag) && !flag);
        assert(!root.member("arr").element(3).exists());
        assert(document.containsKey("v") && !document.containsKey("outer"));
        assert(!root.member("flag").unsignedInteger(sequence));
        assert(!root.member("sequence").boolean(flag));
        assert(!root.member("name").number(number));
    } else if (mode == "unicode") {
        const char* text=R"({"\u006eame":"\"\\\/\b\f\n\r\t\u00e4\uD83D\uDE00","empty":"","nul":"a\u0000b"})";
        assert(document.parse(text,std::strlen(text)));
        char decoded[64];
        assert(document.root().member("name").copyString(decoded,sizeof(decoded)));
        assert(std::string(decoded)=="\"\\/\b\f\n\r\t\xc3\xa4\xf0\x9f\x98\x80");
        assert(document.root().member("empty").copyString(decoded,1) && decoded[0]==0);
        assert(!document.root().member("name").copyString(decoded,2) && decoded[0]==0);
        assert(!document.root().member("nul").copyString(decoded,sizeof(decoded)) && decoded[0]==0);
        assert(!document.root().member("nul").stringEquals("a"));
    } else if (mode == "integers") {
        for (const char* json : {"0","4294967295"}) {
            assert(document.parse(json,std::strlen(json)));
            uint32_t result;
            assert(document.root().unsignedInteger(result));
        }
        for (const char* json : {"-1","-0","1.0","1e0","4294967296","true","\"1\"","null"}) {
            assert(document.parse(json,std::strlen(json)));
            uint32_t result=123;
            assert(!document.root().unsignedInteger(result) && result==123);
        }
        assert(document.parse("1e999",5));
        double result=123;
        assert(!document.root().number(result) && result==123);
    } else if (mode == "long-number") {
        // Every allowed document byte may belong to one finite number.
        const std::string finite = "0.5" + std::string(Document::MAX_BYTES - 3, '0');
        assert(document.parse(finite.data(), finite.size()));
        double result = 123;
        assert(document.root().number(result) && result == 0.5);
        const std::string overflow = "1" + std::string(309, '0');
        assert(document.parse(overflow.data(), overflow.size()));
        result = 123;
        assert(!document.root().number(result) && result == 123);
    } else if (mode == "limits") {
        std::string json="\""+std::string(2046,'a')+"\"";
        assert(document.parse(json.data(),json.size()));
        assert(!document.parse(json.data(),json.size(),256));
        json.insert(1,1,'a'); assert(!document.parse(json.data(),json.size()));
        json="[[[[[[[[0]]]]]]]]"; assert(document.parse(json.data(),json.size()));
        json="["+json+"]"; assert(!document.parse(json.data(),json.size()));
        json="[0";
        for(unsigned i=1;i<127;++i) json+=",0";
        json+="]"; assert(document.parse(json.data(),json.size()));
        json.insert(2,",0"); assert(!document.parse(json.data(),json.size()));
        assert(!document.root().exists() && document.tokenCount()==0);
        assert(document.parse("{}",2));
        auto root=document.root(); assert(root.exists());
        assert(!document.parse("{",1) && !root.exists());
    } else if (mode == "nonterminated") {
        const char data[4]={'1','2','3','4'};
        assert(document.parse(data,4));
        uint32_t value; double number;
        assert(document.root().unsignedInteger(value) && value==1234);
        assert(document.root().number(number) && number==1234);
    } else if (mode == "size") {
        std::cout << sizeof(Document) << " " << sizeof(Value);
    } else assert(false);
}
'''


class BoundedJsonTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.directory = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.directory.cleanup)
        directory = Path(cls.directory.name)
        source = directory / "parser.cpp"
        source.write_text(HARNESS)
        cls.executable = directory / "parser"
        subprocess.run([
            "g++", "-std=c++14", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT / "include"),
            str(source), str(ROOT / "src/network/BoundedJson.cpp"), "-o", str(cls.executable),
        ], check=True)

    def check_parse(self, raw, expected):
        if isinstance(raw, str):
            raw = raw.encode()
        result = subprocess.run([str(self.executable), "accept"], input=raw, capture_output=True, check=True, timeout=5)
        self.assertEqual(result.stdout, b"valid" if expected else b"invalid", raw)

    def run_scenario(self, name):
        subprocess.run([str(self.executable), name], check=True, timeout=5)

    def test_complete_json_grammar(self):
        for text in ('{}', '[]', '0', '-0', 'true', 'false', 'null', '""', '"hello"',
                     '-0.25e+12', ' [ null , { "a" : [true,false] } ]\r\n'):
            with self.subTest(text=text): self.check_parse(text, True)
        for text in ('', ' ', '{', '[', '{"x":', '{"x":1', '[1,]', '{"x":1,}',
                     '{x:1}', '{"x" 1}', '[1 2]', '00', '01', '-01', '+1', '.1', '1.',
                     '1e', '1E+', 'NaN', 'Infinity', 'trueXYZ', 'false0', 'nulltrue',
                     '{}{}', '{}garbage', '{"x":trueXYZ}', '{"x":falseZZZ}', '\v0',
                     '"raw\nnewline"', '"\\x00"', '"unfinished\\', '"\\u00XX"'):
            with self.subTest(text=text): self.check_parse(text, False)

    def test_duplicate_keys_are_rejected_after_decoding(self):
        for text in ('{"a":1,"a":2}', '{"a":1,"\\u0061":2}',
                     '{"x":{"a":1,"a":2}}', '{"ä":1,"\\u00e4":2}',
                     '{"😀":1,"\\ud83d\\ude00":2}',
                     '{"x\\u0000a":1,"x\\u0000a":2}'):
            with self.subTest(text=text): self.check_parse(text, False)
        for text in ('{"a":{"x":1},"b":{"x":2}}', '{"a":{"a":1}}',
                     '{"x\\u0000a":1,"x\\u0000b":2}', '{"a":1,"A":2}'):
            with self.subTest(text=text): self.check_parse(text, True)

    def test_unicode_and_utf8_are_fully_validated(self):
        for text in ('"\\ud800"', '"\\udc00"', '"\\ud800x"', '"\\ud800\\u0061"',
                     '"\\ud800\\ud800"'):
            with self.subTest(text=text): self.check_parse(text, False)
        for raw in (b'"\xc0\xaf"', b'"\xed\xa0\x80"', b'"\xf4\x90\x80\x80"',
                    b'"\xe0\x80\x80"', b'"\xf0\x80\x80\x80"', b'"\x80"', b'"\xc2"'):
            with self.subTest(raw=raw): self.check_parse(raw, False)
        self.check_parse('"ä😀"', True)
        self.run_scenario("unicode")

    def test_type_safe_scoped_views(self): self.run_scenario("views")
    def test_strict_unsigned_integer_and_finite_number(self): self.run_scenario("integers")
    def test_resource_limits_and_failed_parse_invalidate_views(self): self.run_scenario("limits")
    def test_finite_number_may_use_full_document_size(self): self.run_scenario("long-number")
    def test_borrowed_input_does_not_require_nul_termination(self): self.run_scenario("nonterminated")

    def test_generated_valid_documents(self):
        rng = random.Random(12)
        def value(depth=0):
            choices = [None, True, False, rng.randint(-10000, 10000), rng.random(), "ä\\\"😀\n"]
            if depth < 3:
                choices.extend(([value(depth+1) for _ in range(3)],
                                {"a": value(depth+1), "b": value(depth+1)}))
            return rng.choice(choices)
        for _ in range(30): self.check_parse(json.dumps(value(), ensure_ascii=bool(rng.randrange(2))), True)


if __name__ == "__main__": unittest.main()
