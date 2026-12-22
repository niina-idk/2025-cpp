#include "jilog/jilog.hpp"

#include <charconv>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <istream>
#include <limits>
#include <ostream>
#include <sstream>
#include <system_error>

namespace jilog {

error::error(const std::string& message) : std::runtime_error(message) {}

auto make_error_text(position p, const std::string& reason) -> std::string {
    return "ЖИ-1: строка " + std::to_string(p.line) + ", столбец " +
           std::to_string(p.column) + ": " + reason;
}

syntax_error::syntax_error(position where, const std::string& reason)
    : error(make_error_text(where, reason)), where_(where) {}
position syntax_error::where() const noexcept { return where_; }
type_error::type_error(const std::string& reason) : error(reason) {}

node::node() = default;
node::node(node&& other) noexcept
    : kind_(other.kind_), flag_(other.flag_), integer_(other.integer_), real_(other.real_),
      integer_number_(other.integer_number_), text_(std::move(other.text_)), children_(std::move(other.children_)),
      table_index_(std::move(other.table_index_)) {
    other.kind_ = kind::blank;
    other.flag_ = false;
    other.integer_ = 0;
    other.real_ = 0.0;
    other.integer_number_ = false;
    other.text_.clear();
    other.children_.clear();
    other.table_index_.clear();
}
node& node::operator=(node&& other) noexcept {
    if (this != &other) {
        kind_ = other.kind_; flag_ = other.flag_; integer_ = other.integer_; real_ = other.real_;
        integer_number_ = other.integer_number_;
        text_ = std::move(other.text_); children_ = std::move(other.children_);
        table_index_ = std::move(other.table_index_);
        other.kind_ = kind::blank; other.flag_ = false; other.integer_ = 0; other.real_ = 0.0;
        other.text_.clear(); other.children_.clear(); other.table_index_.clear(); other.integer_number_ = false;
    }
    return *this;
}
node::node(bool value) : kind_(kind::flag), flag_(value) {}
node::node(std::int64_t value) : kind_(kind::number), integer_(value), integer_number_(true) {}
node::node(double value) : kind_(kind::number), real_(value), integer_number_(false) {}
node::node(std::string value) : kind_(kind::text), text_(std::move(value)) {}
node::node(const char* value) : node(std::string(value)) {}
node node::make_list() { node result; result.kind_ = kind::list; return result; }
node node::make_table() { node result; result.kind_ = kind::table; return result; }
node::kind node::get_kind() const noexcept { return kind_; }

bool node::as_flag() const {
    if (kind_ != kind::flag) throw type_error("узел не является флагом");
    return flag_;
}
bool node::is_integer_number() const {
    if (kind_ != kind::number) throw type_error("узел не является числом");
    return integer_number_;
}
std::int64_t node::as_integer() const {
    if (kind_ != kind::number || !integer_number_) throw type_error("узел не является целым числом");
    return integer_;
}
double node::as_real() const {
    if (kind_ != kind::number || integer_number_) throw type_error("узел не является вещественным числом");
    return real_;
}
double node::as_number() const {
    if (kind_ == kind::number) return integer_number_ ? static_cast<double>(integer_) : real_;
    throw type_error("узел не является числом");
}
const std::string& node::as_text() const {
    if (kind_ != kind::text) throw type_error("узел не является строкой");
    return text_;
}
const node& node::operator[](std::size_t index) const {
    if (kind_ != kind::list) throw type_error("узел не является списком");
    if (index >= children_.size()) throw std::out_of_range("индекс списка вне диапазона");
    return children_[index];
}
node& node::operator[](std::size_t index) {
    if (kind_ != kind::list) throw type_error("узел не является списком");
    if (index >= children_.size()) throw std::out_of_range("индекс списка вне диапазона");
    return children_[index];
}
const node& node::operator[](const std::string& key) const {
    if (kind_ != kind::table) throw type_error("узел не является таблицей");
    auto found = table_index_.find(key);
    if (found == table_index_.end()) throw std::out_of_range("ключ таблицы не найден: " + key);
    return children_[found->second];
}
node& node::operator[](const std::string& key) {
    if (kind_ != kind::table) throw type_error("узел не является таблицей");
    auto found = table_index_.find(key);
    if (found == table_index_.end()) throw std::out_of_range("ключ таблицы не найден: " + key);
    return children_[found->second];
}
void node::push_back(node value) {
    if (kind_ != kind::list) throw type_error("узел не является списком");
    children_.push_back(std::move(value));
}
bool node::insert(std::string key, node value) {
    if (kind_ != kind::table) throw type_error("узел не является таблицей");
    if (table_index_.find(key) != table_index_.end()) return false;
    const std::size_t value_index = children_.size() + 1;
    children_.emplace_back(std::move(key));
    children_.push_back(std::move(value));
    table_index_.emplace(children_[value_index - 1].as_text(), value_index);
    return true;
}
std::size_t node::size() const noexcept {
    if (kind_ == kind::list) return children_.size();
    if (kind_ == kind::table) return table_index_.size();
    return 0;
}
bool node::contains(const std::string& key) const {
    return kind_ == kind::table && table_index_.find(key) != table_index_.end();
}
const node& node::table_key_at(std::size_t pair_index) const {
    if (kind_ != kind::table) throw type_error("узел не является таблицей");
    if (pair_index >= size()) throw std::out_of_range("индекс пары таблицы вне диапазона");
    return children_[pair_index * 2];
}
const node& node::table_value_at(std::size_t pair_index) const {
    if (kind_ != kind::table) throw type_error("узел не является таблицей");
    if (pair_index >= size()) throw std::out_of_range("индекс пары таблицы вне диапазона");
    return children_[pair_index * 2 + 1];
}
bool operator==(const node& a, const node& b) {
    if (a.kind_ != b.kind_) return false;
    switch (a.kind_) {
    case node::kind::blank: return true;
    case node::kind::flag: return a.flag_ == b.flag_;
    case node::kind::number: return a.integer_number_ == b.integer_number_ &&
        (a.integer_number_ ? a.integer_ == b.integer_ : a.real_ == b.real_);
    case node::kind::text: return a.text_ == b.text_;
    case node::kind::list: return a.children_ == b.children_;
    case node::kind::table: return a.children_ == b.children_;
    }
    return false;
}
bool operator!=(const node& a, const node& b) { return !(a == b); }

namespace {

bool is_continuation(unsigned char c) { return (c & 0xC0U) == 0x80U; }

struct decoded {
    std::uint32_t codepoint;
    std::size_t length;
};

bool decode_utf8(std::string_view s, std::size_t at, decoded& out) {
    if (at >= s.size()) return false;
    const auto c0 = static_cast<unsigned char>(s[at]);
    if (c0 <= 0x7F) { out = {c0, 1}; return true; }
    if (c0 >= 0xC2 && c0 <= 0xDF) {
        if (at + 1 >= s.size()) return false;
        const auto c1 = static_cast<unsigned char>(s[at + 1]);
        if (!is_continuation(c1)) return false;
        out = {static_cast<std::uint32_t>(((c0 & 0x1F) << 6) | (c1 & 0x3F)), 2}; return true;
    }
    if (c0 >= 0xE0 && c0 <= 0xEF) {
        if (at + 2 >= s.size()) return false;
        const auto c1 = static_cast<unsigned char>(s[at + 1]);
        const auto c2 = static_cast<unsigned char>(s[at + 2]);
        if (!is_continuation(c1) || !is_continuation(c2)) return false;
        if ((c0 == 0xE0 && c1 < 0xA0) || (c0 == 0xED && c1 >= 0xA0)) return false;
        out = {static_cast<std::uint32_t>(((c0 & 0x0F) << 12) | ((c1 & 0x3F) << 6) | (c2 & 0x3F)), 3}; return true;
    }
    if (c0 >= 0xF0 && c0 <= 0xF4) {
        if (at + 3 >= s.size()) return false;
        const auto c1 = static_cast<unsigned char>(s[at + 1]);
        const auto c2 = static_cast<unsigned char>(s[at + 2]);
        const auto c3 = static_cast<unsigned char>(s[at + 3]);
        if (!is_continuation(c1) || !is_continuation(c2) || !is_continuation(c3)) return false;
        if ((c0 == 0xF0 && c1 < 0x90) || (c0 == 0xF4 && c1 > 0x8F)) return false;
        out = {static_cast<std::uint32_t>(((c0 & 7) << 18) | ((c1 & 0x3F) << 12) | ((c2 & 0x3F) << 6) | (c3 & 0x3F)), 4}; return true;
    }
    return false;
}

void append_utf8(std::string& out, std::uint32_t cp) {
    if (cp <= 0x7F) out.push_back(static_cast<char>(cp));
    else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

class parser {
public:
    parser(std::string_view input, std::size_t max_depth) : input_(input), max_depth_(max_depth) {}

    node run() {
        skip_space();
        node result = parse_value(1);
        skip_space();
        if (!at_end()) fail(current(), "недопустим хвостовой символ");
        return result;
    }

private:
    std::string_view input_;
    std::size_t byte_ = 0;
    position pos_{};
    std::size_t max_depth_;

    bool at_end() const { return byte_ >= input_.size(); }
    position current() const { return pos_; }
    [[noreturn]] void fail(position p, const std::string& reason) const { throw syntax_error(p, reason); }
    [[noreturn]] void expected(const std::string& token) const { fail(pos_, "ожидался " + token); }

    char peek() const { return at_end() ? '\0' : input_[byte_]; }
    char take_ascii() {
        char c = input_[byte_++];
        if (c == '\n') { ++pos_.line; pos_.column = 1; }
        else if (c != '\r') ++pos_.column;
        return c;
    }
    void skip_space() {
        while (!at_end()) {
            char c = peek();
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') take_ascii();
            else break;
        }
    }
    bool consume(char c) {
        if (!at_end() && peek() == c) { take_ascii(); return true; }
        return false;
    }
    void require(char c, const std::string& name) { if (!consume(c)) expected(name); }

    std::uint32_t read_hex4(position start) {
        std::uint32_t value = 0;
        for (int i = 0; i < 4; ++i) {
            if (at_end()) fail(pos_, "ожидалась hex-цифра");
            position digit_pos = pos_;
            char c = take_ascii();
            unsigned digit;
            if (c >= '0' && c <= '9') digit = static_cast<unsigned>(c - '0');
            else if (c >= 'a' && c <= 'f') digit = static_cast<unsigned>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') digit = static_cast<unsigned>(c - 'A' + 10);
            else fail(digit_pos, "недопустим hex-символ");
            value = (value << 4) | digit;
        }
        (void)start;
        return value;
    }

    std::string parse_string() {
        require('"', "кавычка");
        std::string result;
        while (!at_end()) {
            position char_pos = pos_;
            unsigned char c = static_cast<unsigned char>(peek());
            if (c == '"') { take_ascii(); return result; }
            if (c < 0x20) fail(char_pos, "недопустим управляющий символ");
            if (c == '\\') {
                take_ascii();
                if (at_end()) fail(pos_, "ожидалась escape-последовательность");
                char e = take_ascii();
                switch (e) {
                case '"': result.push_back('"'); break;
                case '\\': result.push_back('\\'); break;
                case '/': result.push_back('/'); break;
                case 'b': result.push_back('\b'); break;
                case 'f': result.push_back('\f'); break;
                case 'n': result.push_back('\n'); break;
                case 'r': result.push_back('\r'); break;
                case 't': result.push_back('\t'); break;
                case 'u': {
                    std::uint32_t cp = read_hex4(char_pos);
                    if (cp >= 0xD800 && cp <= 0xDBFF) {
                        if (byte_ + 2 > input_.size() || input_[byte_] != '\\' || input_[byte_ + 1] != 'u')
                            fail(char_pos, "недопустим одиночный старший суррогат");
                        take_ascii(); take_ascii();
                        std::uint32_t low = read_hex4(char_pos);
                        if (low < 0xDC00 || low > 0xDFFF) fail(char_pos, "недопустима пара суррогатов");
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                    } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                        fail(char_pos, "недопустим одиночный младший суррогат");
                    }
                    append_utf8(result, cp);
                    break;
                }
                default: fail(char_pos, "недопустим escape-символ");
                }
                continue;
            }
            decoded d{};
            if (!decode_utf8(input_, byte_, d)) fail(char_pos, "недопустим UTF-8 символ");
            result.append(input_.substr(byte_, d.length));
            byte_ += d.length;
            ++pos_.column;
        }
        fail(pos_, "ожидалась закрывающая кавычка");
    }

    node parse_number() {
        position start = pos_;
        std::size_t begin = byte_;
        consume('-');
        if (at_end()) fail(start, "ожидалась цифра числа");
        if (peek() == '0') {
            take_ascii();
            if (!at_end() && peek() >= '0' && peek() <= '9') fail(pos_, "недопустима ведущая цифра");
        } else if (peek() >= '1' && peek() <= '9') {
            while (!at_end() && peek() >= '0' && peek() <= '9') take_ascii();
        } else fail(pos_, "ожидалась цифра числа");

        bool real = false;
        if (consume('.')) {
            real = true;
            if (at_end() || peek() < '0' || peek() > '9') expected("цифра после точки");
            while (!at_end() && peek() >= '0' && peek() <= '9') take_ascii();
        }
        if (!at_end() && (peek() == 'e' || peek() == 'E')) {
            real = true; take_ascii();
            if (!at_end() && (peek() == '+' || peek() == '-')) take_ascii();
            if (at_end() || peek() < '0' || peek() > '9') expected("цифра экспоненты");
            while (!at_end() && peek() >= '0' && peek() <= '9') take_ascii();
        }
        std::string token(input_.substr(begin, byte_ - begin));
        if (!real) {
            std::int64_t value = 0;
            auto parsed = std::from_chars(token.data(), token.data() + token.size(), value);
            if (parsed.ec == std::errc{} && parsed.ptr == token.data() + token.size()) return node(value);
            // Integer outside int64 range is interpreted as double.
        }
        char* end = nullptr;
        errno = 0;
        long double wide = std::strtold(token.c_str(), &end);
        if (end != token.c_str() + token.size() || !std::isfinite(wide) ||
            std::fabs(wide) > static_cast<long double>(std::numeric_limits<double>::max()))
            fail(start, "недопустимо число вне диапазона double");
        if (wide != 0.0L && std::fabs(wide) < 2.2e-308L) return node(0.0);
        double value = static_cast<double>(wide);
        if (!std::isfinite(value)) fail(start, "недопустимо число вне диапазона double");
        return node(value);
    }

    bool match_word(std::string_view word) {
        if (input_.substr(byte_, word.size()) != word) return false;
        for (std::size_t i = 0; i < word.size(); ++i) take_ascii();
        return true;
    }

    node parse_value(std::size_t depth) {
        if (at_end()) expected("значение");
        switch (peek()) {
        case 'n': if (match_word("null")) return node(); break;
        case 't': if (match_word("true")) return node(true); break;
        case 'f': if (match_word("false")) return node(false); break;
        case '"': return node(parse_string());
        case '[': return parse_list(depth);
        case '{': return parse_table(depth);
        default:
            if (peek() == '-' || (peek() >= '0' && peek() <= '9')) return parse_number();
        }
        fail(pos_, "недопустим символ начала значения");
    }

    void check_depth(position opening, std::size_t depth) {
        if (depth > max_depth_) fail(opening, "недопустима глубина контейнера");
    }

    node parse_list(std::size_t depth) {
        position opening = pos_; check_depth(opening, depth); take_ascii();
        node result = node::make_list(); skip_space();
        if (consume(']')) return result;
        while (true) {
            skip_space(); result.push_back(parse_value(depth + 1)); skip_space();
            if (consume(']')) return result;
            require(',', "запятая"); skip_space();
            if (consume(']')) return result; // C=2: trailing comma
        }
    }

    node parse_table(std::size_t depth) {
        position opening = pos_; check_depth(opening, depth); take_ascii();
        node result = node::make_table(); skip_space();
        if (consume('}')) return result;
        while (true) {
            skip_space();
            if (peek() != '"') expected("строковый ключ");
            position key_pos = pos_;
            std::string key = parse_string(); skip_space(); require(':', "двоеточие"); skip_space();
            node value = parse_value(depth + 1);
            if (!result.insert(key, std::move(value))) {
                // B=1: keep the first value and ignore later values.
            }
            (void)key_pos;
            skip_space();
            if (consume('}')) return result;
            require(',', "запятая"); skip_space();
            if (consume('}')) return result; // C=2: trailing comma
        }
    }
};

void append_hex4(std::string& out, std::uint16_t value) {
    static constexpr char digits[] = "0123456789abcdef";
    out += "\\u";
    for (int shift = 12; shift >= 0; shift -= 4) out.push_back(digits[(value >> shift) & 0xF]);
}

void write_string(std::string& out, const std::string& value) {
    out.push_back('"');
    std::size_t i = 0;
    while (i < value.size()) {
        unsigned char c = static_cast<unsigned char>(value[i]);
        if (c < 0x7F) {
            switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) append_hex4(out, c);
                else out.push_back(static_cast<char>(c));
            }
            ++i;
        } else {
            decoded d{};
            if (!decode_utf8(value, i, d)) throw type_error("строка узла содержит некорректный UTF-8");
            std::uint32_t cp = d.codepoint;
            if (cp <= 0xFFFF) append_hex4(out, static_cast<std::uint16_t>(cp));
            else {
                cp -= 0x10000;
                append_hex4(out, static_cast<std::uint16_t>(0xD800 + (cp >> 10)));
                append_hex4(out, static_cast<std::uint16_t>(0xDC00 + (cp & 0x3FF)));
            }
            i += d.length;
        }
    }
    out.push_back('"');
}

std::string format_real(double value) {
    if (!std::isfinite(value)) throw type_error("нельзя записать бесконечное или NaN число");
    if (value == 0.0 && std::signbit(value)) return "-0.0";
    // Fixed notation can require more than 300 characters for extreme doubles.
    char buffer[1024];
    auto result = std::to_chars(buffer, buffer + sizeof(buffer), value, std::chars_format::fixed);
    if (result.ec != std::errc{}) throw type_error("не удалось записать число");
    std::string s(buffer, result.ptr);
    auto e = s.find_first_of("eE");
    if (e == std::string::npos) {
        if (s.find('.') == std::string::npos) s += ".0";
        else {
            while (s.back() == '0') s.pop_back();
            if (s.back() == '.') s.push_back('0');
        }
    } else {
        std::string mantissa = s.substr(0, e);
        int exponent = std::stoi(s.substr(e + 1));
        if (mantissa.find('.') != std::string::npos) {
            while (mantissa.back() == '0') mantissa.pop_back();
            if (mantissa.back() == '.') mantissa.push_back('0');
        }
        s = mantissa + "e" + (exponent >= 0 ? "+" : "-") + std::to_string(std::abs(exponent));
    }
    return s;
}

class serializer {
public:
    explicit serializer(writer::options settings) : settings_(settings) {}
    std::string run(const node& value) {
        write(value, 1);
        if (settings_.pretty) out_.push_back('\n');
        return out_;
    }
private:
    writer::options settings_;
    std::string out_;
    void indent(std::size_t level) { out_.append(level * settings_.indent, ' '); }
    void newline(std::size_t level) { out_.push_back('\n'); indent(level); }
    void write(const node& n, std::size_t level) {
        switch (n.get_kind()) {
        case node::kind::blank: out_ += "null"; break;
        case node::kind::flag: out_ += n.as_flag() ? "true" : "false"; break;
        case node::kind::number:
            if (n.is_integer_number()) out_ += std::to_string(n.as_integer());
            else out_ += format_real(n.as_real());
            break;
        case node::kind::text: write_string(out_, n.as_text()); break;
        case node::kind::list:
            out_.push_back('[');
            if (n.size() != 0) {
                for (std::size_t i = 0; i < n.size(); ++i) {
                    if (i != 0) out_.push_back(',');
                    if (settings_.pretty) newline(level);
                    write(n[i], level + 1);
                }
                if (settings_.pretty) newline(level - 1);
            }
            out_.push_back(']');
            break;
        case node::kind::table:
            out_.push_back('{');
            if (n.size() != 0) {
                for (std::size_t i = 0; i < n.size(); ++i) {
                    if (i != 0) out_.push_back(',');
                    if (settings_.pretty) newline(level);
                    write_string(out_, n.table_key_at(i).as_text());
                    out_.push_back(':');
                    if (settings_.pretty) out_.push_back(' ');
                    write(n.table_value_at(i), level + 1);
                }
                if (settings_.pretty) newline(level - 1);
            }
            out_.push_back('}');
            break;
        }
    }
};

} // namespace

reader::reader() = default;
reader::reader(options settings) : settings_(settings) {}
node reader::parse(std::string_view input) const { return parser(input, settings_.max_depth).run(); }
node reader::parse_stream(std::istream& input) const {
    std::ostringstream buffer; buffer << input.rdbuf();
    if (input.bad()) throw error("ошибка чтения входного потока");
    return parse(buffer.str());
}
writer::writer() = default;
writer::writer(options settings) : settings_(settings) {}
std::string writer::dump(const node& value) const { return serializer(settings_).run(value); }
std::ostream& operator<<(std::ostream& output, const node& value) { output << writer{}.dump(value); return output; }

} // namespace jilog
