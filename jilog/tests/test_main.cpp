#include "jilog/jilog.hpp"

#include <cstdlib>
#include <iostream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {
int passed = 0;
int failed = 0;

void check(bool condition, const std::string& name) {
    if (condition) { ++passed; std::cout << "[OK] " << name << '\n'; }
    else { ++failed; std::cerr << "[FAIL] " << name << '\n'; }
}

template <class Function>
void check_throws(Function function, const std::string& name) {
    try { function(); check(false, name); }
    catch (const std::exception&) { check(true, name); }
}

void test_values() {
    jilog::reader r;
    check(r.parse("null").get_kind() == jilog::node::kind::blank, "blank value");
    check(r.parse("true").as_flag(), "true flag");
    check(!r.parse("false").as_flag(), "false flag");
    check(r.parse("0").as_integer() == 0, "zero integer");
    check(r.parse("123").as_integer() == 123, "integer value");
    check(r.parse("-123").as_integer() == -123, "negative integer");
    check(r.parse("2.50e1").as_real() == 25.0, "real value");
    check(r.parse("\"hello\"").as_text() == "hello", "text value");
    check(r.parse("[]").size() == 0, "empty list");
    check(r.parse("{}").size() == 0, "empty table");
    check(r.parse("[1]")[0].as_integer() == 1, "single item list");
}

void test_strings() {
    jilog::reader r;
    const auto value = r.parse("\"\\b\\f\\n\\r\\t\\\"\\\\\\/\\u0041\\uD83D\\uDE00\"").as_text();
    check(value == std::string("\b\f\n\r\t\"\\/A") + "\xF0\x9F\x98\x80", "all escapes and surrogate pair");
    check(jilog::writer{}.dump(jilog::node("/")) == "\"/\"", "slash is not escaped");
    check_throws([&] { r.parse("\"\\uD83D\""); }, "orphan high surrogate rejected");
    check_throws([&] { r.parse("\"\\uDE00\""); }, "orphan low surrogate rejected");
    check_throws([&] { r.parse("\"\\uDE00\\uD83D\""); }, "reversed surrogate pair rejected");
    check_throws([&] { r.parse("\"\\x41\""); }, "unknown escape rejected");
    check_throws([&] { r.parse("\"\\u12\""); }, "short unicode escape rejected");
    check_throws([&] { r.parse(std::string("\"\xC3\"", 3)); }, "truncated UTF-8 rejected in string");
    check_throws([&] { r.parse(std::string("\xC3", 1)); }, "truncated UTF-8 rejected outside string");
    const std::string controls = std::string("\"\\u0000\\n\"");
    const auto decoded_controls = r.parse(controls).as_text();
    check(decoded_controls.size() == 2 && decoded_controls[0] == '\0' && decoded_controls[1] == '\n',
          "escaped NUL and LF retained");
    check(jilog::writer{}.dump(r.parse(controls)) == "\"\\u0000\\n\"",
          "escaped controls written canonically");
    const std::string del_text = std::string("\"") + char(0x7F) + "\"";
    check(jilog::writer{}.dump(r.parse(del_text)) == "\"\\u007f\"",
          "U+007F is escaped for D1");
}

void test_numbers() {
    jilog::reader r;
    check(r.parse("-0").as_integer() == 0, "negative zero is integer zero for A0");
    check(r.parse("0.5").as_real() == 0.5, "fractional number");
    check(r.parse("1e10").as_real() == 1e10, "positive exponent");
    check(r.parse("1E-10").as_real() == 1e-10, "negative exponent");
    check(r.parse("1e+3").as_real() == 1000.0, "positive signed exponent");
    check(r.parse("1e-400").as_real() == 0.0, "underflow becomes zero");
    check(r.parse("2.3e-308").as_real() > 0.0, "small representable double retained");
    check(r.parse("1.7976931348623157e308").as_real() > 1e308, "maximum double accepted");
    check_throws([&] { r.parse("1.7976931348623158e308"); }, "value above maximum double rejected");
    check_throws([&] { r.parse("1e400"); }, "overflow rejected");
    for (const std::string bad : {"01", "1.", ".5", "1e", "+1", "NaN", "Infinity", "-"})
        check_throws([&] { r.parse(bad); }, "invalid number " + bad);
}

void test_tables_and_variant() {
    jilog::reader r;
    auto t = r.parse("{\"a\":1,\"a\":2,\"b\":3,}");
    check(t["a"].as_integer() == 1, "B1 keeps first duplicate");
    check(t["b"].as_integer() == 3, "table lookup");
    check(t.size() == 2, "duplicate does not add table entry");
    check_throws([&] { r.parse("[1, 2, // no comments\n 3]"); }, "comments rejected for C2");
    check(r.parse("[1,2,]").size() == 2, "trailing comma accepted for C2");
    check(r.parse("{\"a\":{\"x\":1,\"x\":2}}")["a"]["x"].as_integer() == 1,
          "nested duplicate keeps first value");
    check_throws([&] { r.parse("{\"a\" 1}"); }, "missing colon rejected");
    check_throws([&] { r.parse("{\"a\"}"); }, "missing table value rejected");
    check_throws([&] { r.parse("{\"a\":1::2}"); }, "second colon rejected");
    check(jilog::writer{}.dump(t) == "{\"a\":1,\"b\":3}", "table output preserves insertion order");
    check_throws([&] { r.parse("{a:1}"); }, "bare key rejected for C2");
    check_throws([&] { r.parse("[1,]x"); }, "trailing garbage rejected");
    check_throws([&] { r.parse(""); }, "empty input rejected");
    check_throws([&] { r.parse("{"); }, "unclosed table rejected");
    check_throws([&] { r.parse("[1,"); }, "unclosed list rejected");
}

void test_writer() {
    jilog::reader r;
    jilog::writer compact;
    jilog::writer pretty({true, 2});
    check(compact.dump(r.parse("{\"a\":[1,2],\"b\":null}")) == "{\"a\":[1,2],\"b\":null}", "compact golden output");
    const std::string expected = "{\n  \"a\": [\n    1,\n    2\n  ],\n  \"b\": null\n}\n";
    check(pretty.dump(r.parse("{\"a\":[1,2],\"b\":null}")) == expected, "pretty golden output");
    check(pretty.dump(r.parse("[]")) == "[]\n", "pretty empty list");
    check(compact.dump(r.parse("\"A\\n\\\\\"")) == "\"A\\n\\\\\"", "string canonical escapes");
    check(compact.dump(r.parse("2.50e1")) == "25.0", "A0 real canonical form");
    check(compact.dump(r.parse("25")) == "25", "A0 integer canonical form");
    check(compact.dump(r.parse("1e+3")) == "1000.0", "A0 exponent normalized to decimal");
    check(compact.dump(r.parse("-0.0")) == "-0.0", "negative real zero preserved");
    check(r.parse(compact.dump(r.parse("1.7976931348623157e308"))) == r.parse("1.7976931348623157e308"),
          "maximum double round trip");
    check(compact.dump(r.parse("-0")) == "0", "A0 integer negative zero canonical form");
    check(compact.dump(r.parse("\"\\u00b0C\"")) == "\"\\u00b0C\"", "D1 escapes non-ASCII");
}

void test_byte_oracles() {
    jilog::reader r;
    jilog::writer w;
    const std::vector<std::pair<std::string, std::string>> cases = {
        {"null", "null"}, {"true", "true"}, {"false", "false"},
        {"0", "0"}, {"-12", "-12"}, {"0.5", "0.5"}, {"2.50e1", "25.0"},
        {"1e+3", "1000.0"}, {"[]", "[]"}, {"{}", "{}"},
        {R"("abc")", R"("abc")"}, {R"("\/")", R"("/")"},
        {R"("\u00e9")", R"("\u00e9")"},
        {R"("\uD83D\uDE00")", R"("\ud83d\ude00")"},
        {R"("\b")", R"("\b")"}, {R"("\f")", R"("\f")"},
        {R"("\n")", R"("\n")"}, {R"("\r")", R"("\r")"},
        {R"("\t")", R"("\t")"}, {R"("\u0000")", R"("\u0000")"},
        {"[1,2]", "[1,2]"}, {R"({"b":2,"a":1})", R"({"b":2,"a":1})"}
    };
    for (std::size_t i = 0; i < cases.size(); ++i)
        check(w.dump(r.parse(cases[i].first)) == cases[i].second, "byte oracle " + std::to_string(i + 1));
}

void test_node_model() {
    jilog::node original = jilog::node::make_table();
    jilog::node list = jilog::node::make_list();
    list.push_back(jilog::node(std::int64_t{7}));
    original.insert("values", std::move(list));
    jilog::node copy = original;
    copy["values"][0] = jilog::node(std::int64_t{9});
    check(original["values"][0].as_integer() == 7, "deep copy independent");
    check(copy != original, "deep equality detects difference");
    jilog::node moved = std::move(copy);
    check(moved["values"][0].as_integer() == 9, "move preserves value");
    check(copy.get_kind() == jilog::node::kind::blank, "moved-from node is blank");
    check_throws([&] { original["missing"]; }, "missing table key throws");
    check_throws([&] { original["values"][4]; }, "list index out of range throws");
    check_throws([&] { original.as_flag(); }, "wrong typed access throws");
    jilog::node x = jilog::node::make_table();
    jilog::node y = jilog::node::make_table();
    x.insert("a", jilog::node(std::int64_t{1})); x.insert("b", jilog::node(std::int64_t{2}));
    y.insert("b", jilog::node(std::int64_t{2})); y.insert("a", jilog::node(std::int64_t{1}));
    check(x != y, "table equality includes insertion order");
    jilog::node large = jilog::node::make_table();
    for (int i = 0; i < 100000; ++i)
        large.insert("key" + std::to_string(i), jilog::node(static_cast<std::int64_t>(i)));
    check(large.size() == 100000 && large["key99999"].as_integer() == 99999,
          "100000-key table lookup");
}

void test_depth_stream_and_roundtrip() {
    jilog::reader r;
    std::istringstream input("[1,2]");
    check(r.parse_stream(input).size() == 2, "stream parser");
    check(r.parse("[1,\r\n2]").size() == 2, "CRLF whitespace accepted");
    check(jilog::writer{}.dump(r.parse("-12")) == "-12", "golden g7 negative integer");
    jilog::reader shallow({2});
    check(shallow.parse("[[1]]").size() == 1, "depth two accepted");
    check_throws([&] { shallow.parse("[[[]]]"); }, "depth limit enforced");
    std::string below_limit(479, '['); below_limit += '0'; below_limit.append(479, ']');
    check(r.parse(below_limit).get_kind() == jilog::node::kind::list, "depth E-1 accepted");
    std::string above_limit(481, '['); above_limit += '0'; above_limit.append(481, ']');
    try { r.parse(above_limit); check(false, "depth E+1 rejected"); }
    catch (const jilog::syntax_error& e) {
        check(e.where().line == 1 && e.where().column == 481, "depth error points to opening bracket");
    }
    std::string deep_table;
    for (int i = 0; i < 481; ++i) deep_table += "{\"x\":";
    deep_table += "0";
    deep_table.append(481, '}');
    check_throws([&] { r.parse(deep_table); }, "table nesting also respects depth limit");
    for (const std::string text : {"null", "true", "[1,2,{\"x\":\"y\"}]", "{\"z\":0,\"a\":[]}"}) {
        auto value = r.parse(text);
        check(r.parse(jilog::writer{}.dump(value)) == value, "round trip " + text);
    }
}

void test_control_documents() {
    const std::string doc1 = "{\n  \"sensor\" : \"t-04\" ,\n  \"readings\" : [ 1 , 2.50e1 , -0 ] ,\n  \"meta\" : { \"unit\" : \"\\u00b0C\" , \"unit\" : \"\\u00b0K\" } ,\n  \"ok\" : true\n}";
    jilog::reader r;
    auto value = r.parse(doc1);
    jilog::writer pretty({true, 2});
    const std::string expected = "{\n  \"sensor\": \"t-04\",\n  \"readings\": [\n    1,\n    25.0,\n    0\n  ],\n  \"meta\": {\n    \"unit\": \"\\u00b0C\"\n  },\n  \"ok\": true\n}\n";
    check(pretty.dump(value) == expected, "control document 1 exact output");
    check_throws([&] { r.parse("[\n  1, 2, // three\n]"); }, "control document 2 rejects comment");
}

void test_coordinates_and_fuzzer() {
    jilog::reader r;
    try { r.parse("[\n  1, 2, // три\n]"); check(false, "control doc 2 coordinate"); }
    catch (const jilog::syntax_error& e) {
        check(e.where().line == 2 && e.where().column == 9, "control doc 2 coordinate 2:9");
        check(std::string(e.what()).find("ЖИ-1: строка 2, столбец 9:") == 0, "diagnostic prefix");
    }
    try { r.parse("\"é\" ?"); check(false, "Unicode column coordinate"); }
    catch (const jilog::syntax_error& e) {
        check(e.where().line == 1 && e.where().column == 5, "column counts code points, not bytes");
    }
    // Deterministic mutation smoke test: deletion, insertion, duplication and truncation.
    const std::string seed = "{\"a\":[1,2,3],\"b\":\"text\"}";
    unsigned state = 0x12345678U;
    for (int i = 0; i < 10000; ++i) {
        state = state * 1664525U + 1013904223U;
        std::string changed = seed;
        std::size_t at = state % changed.size();
        switch (i % 4) {
        case 0: changed.erase(at, 1); break;
        case 1: changed.insert(at, 1, static_cast<char>((state >> 8) & 0xFF)); break;
        case 2: changed.insert(at, changed.substr(at, 2)); break;
        case 3: changed.resize(at); break;
        }
        try { (void)r.parse(changed); } catch (const std::exception&) {}
    }
    check(true, "10000 deterministic input mutations did not crash");
}

} // namespace

int main() {
    test_values();
    test_strings();
    test_numbers();
    test_tables_and_variant();
    test_writer();
    test_byte_oracles();
    test_node_model();
    test_depth_stream_and_roundtrip();
    test_control_documents();
    test_coordinates_and_fuzzer();
    std::cout << "\nPassed: " << passed << ", failed: " << failed << '\n';
    return failed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
