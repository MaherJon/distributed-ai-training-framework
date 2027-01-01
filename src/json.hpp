// MAHE 轻量 JSON（解析 / 序列化），零第三方依赖。
#pragma once

#include <string>
#include <utility>
#include <vector>

namespace mahe {

class Json {
 public:
  enum class Type { Null, Bool, Number, String, Array, Object };

  Type type = Type::Null;
  bool b = false;
  double num = 0.0;
  std::string str;
  std::vector<Json> arr;
  std::vector<std::pair<std::string, Json>> obj;

  Json() = default;

  static Json null() { return Json(); }
  static Json boolean(bool v);
  static Json number(double v);
  static Json integer(long long v);
  static Json string(std::string v);
  static Json array();
  static Json object();

  bool is_null() const { return type == Type::Null; }
  bool is_bool() const { return type == Type::Bool; }
  bool is_number() const { return type == Type::Number; }
  bool is_string() const { return type == Type::String; }
  bool is_array() const { return type == Type::Array; }
  bool is_object() const { return type == Type::Object; }

  bool has(const std::string& key) const;
  const Json& get(const std::string& key) const;
  Json& set(const std::string& key, Json value);
  void push(Json value);

  std::string as_string(const std::string& def = "") const;
  double as_double(double def = 0.0) const;
  long long as_int(long long def = 0) const;
  bool as_bool(bool def = false) const;

  std::string dump(int indent = -1) const;
  static bool parse(const std::string& text, Json& out,
                    std::string* err = nullptr);
};

}  // namespace mahe
