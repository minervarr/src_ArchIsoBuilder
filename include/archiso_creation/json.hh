// Ordered JSON value, parser and writer that reproduce Python's json module: the same error messages
// ("Expecting value: line 1 column 1 (char 0)"), json.dumps(indent=2) layout (ensure_ascii, key order kept).
#pragma once

#include <string>
#include <utility>
#include <vector>

namespace aic::json {

class Value {
 public:
  enum class Type { Null, Bool, Int, Float, String, Array, Object };
  using Members = std::vector<std::pair<std::string, Value>>;

  Value() = default;
  static Value null() { return Value(); }
  static Value boolean(bool b);
  static Value integer(long long n);
  static Value integer_text(std::string digits);  // arbitrary size, already normalised
  static Value floating(double d);
  static Value string(std::string s);
  static Value array();
  static Value array_of(const std::vector<std::string>& items);
  static Value object();

  Type type() const { return type_; }
  bool is_null() const { return type_ == Type::Null; }
  bool is_string() const { return type_ == Type::String; }
  bool is_array() const { return type_ == Type::Array; }
  bool is_object() const { return type_ == Type::Object; }
  bool as_bool() const { return bool_; }
  long long as_int() const { return int_; }
  double as_float() const { return float_; }
  const std::string& text() const { return text_; }  // String content or Int digits
  const std::vector<Value>& items() const { return items_; }
  const Members& members() const { return members_; }
  const Value* find(const std::string& key) const;

  Value& push(Value v);                        // arrays
  Value& set(const std::string& key, Value v);  // objects: replaces in place, keeps first position

 private:
  Type type_ = Type::Null;
  bool bool_ = false;
  long long int_ = 0;
  double float_ = 0;
  std::string text_;
  std::vector<Value> items_;
  Members members_;
};

// json.loads: throws Error("JSONDecodeError", "<msg>: line L column C (char N)").
Value parse(const std::string& text);
// json.dumps(value, indent=2) (indent < 0 = compact with ", " and ": " separators, as the default).
std::string dumps(const Value& value, int indent = 2);
// Python repr() of a float, as json.dumps writes it.
std::string float_repr(double d);

// Remove // and /* */ comments (outside strings) so JSONC can be checked.
std::string strip_jsonc(const std::string& text);

}  // namespace aic::json
