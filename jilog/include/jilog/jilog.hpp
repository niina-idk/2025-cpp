#pragma once

#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace jilog {

struct position {
    std::size_t line = 1;
    std::size_t column = 1;
};

class error : public std::runtime_error {
public:
    explicit error(const std::string& message);
};

class syntax_error : public error {
public:
    syntax_error(position where, const std::string& reason);
    position where() const noexcept;
private:
    position where_;
};

class type_error : public error {
public:
    explicit type_error(const std::string& reason);
};

class node {
public:
    enum class kind { blank, flag, number, text, list, table };

    node();
    node(const node&) = default;
    node& operator=(const node&) = default;
    node(node&& other) noexcept;
    node& operator=(node&& other) noexcept;
    explicit node(bool value);
    explicit node(std::int64_t value);
    explicit node(double value);
    explicit node(std::string value);
    explicit node(const char* value);

    static node make_list();
    static node make_table();

    kind get_kind() const noexcept;
    bool as_flag() const;
    bool is_integer_number() const;
    std::int64_t as_integer() const;
    double as_real() const;
    double as_number() const;
    const std::string& as_text() const;

    const node& operator[](std::size_t index) const;
    node& operator[](std::size_t index);
    const node& operator[](const std::string& key) const;
    node& operator[](const std::string& key);

    void push_back(node value);
    // Returns false if the key already exists. The first value is retained.
    bool insert(std::string key, node value);
    std::size_t size() const noexcept;
    bool contains(const std::string& key) const;
    const node& table_key_at(std::size_t pair_index) const;
    const node& table_value_at(std::size_t pair_index) const;

    friend bool operator==(const node& left, const node& right);
    friend bool operator!=(const node& left, const node& right);

private:
    kind kind_ = kind::blank;
    bool flag_ = false;
    std::int64_t integer_ = 0;
    double real_ = 0.0;
    bool integer_number_ = false;
    std::string text_;
    // For a table, children_ stores key,value,key,value... in insertion order.
    std::vector<node> children_;
    // Maps a key to the index of its value in children_.
    std::unordered_map<std::string, std::size_t> table_index_;
};

class reader {
public:
    struct options {
        std::size_t max_depth = 480;
    };

    reader();
    explicit reader(options settings);
    node parse(std::string_view input) const;
    node parse_stream(std::istream& input) const;
private:
    options settings_;
};

class writer {
public:
    struct options {
        bool pretty = false;
        std::size_t indent = 2;
    };

    writer();
    explicit writer(options settings);
    std::string dump(const node& value) const;
private:
    options settings_;
};

std::ostream& operator<<(std::ostream& output, const node& value);

} // namespace jilog
