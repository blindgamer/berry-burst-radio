// Small JSON value (parse + dump). Objects keep insertion order.
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace wd {

class Json {
 public:
  enum class Type { Null, Bool, Number, String, Array, Object };
  Json() = default;
  Json(std::nullptr_t) {}
  Json(bool b) : t_(Type::Bool), b_(b) {}
  Json(int v) : t_(Type::Number), n_(v) {}
  Json(int64_t v) : t_(Type::Number), n_(double(v)) {}
  Json(double v) : t_(Type::Number), n_(v) {}
  Json(float v) : t_(Type::Number), n_(double(v)) {}
  Json(const char* s) : t_(Type::String), s_(s ? s : "") {}
  Json(const std::string& s) : t_(Type::String), s_(s) {}
  static Json array();
  static Json object();

  static Json parse(const std::string& text, std::string* err = nullptr);
  std::string dump(bool pretty = false) const;

  Type type() const { return t_; }
  bool isNull() const { return t_ == Type::Null; }
  bool isObject() const { return t_ == Type::Object; }
  bool isArray() const { return t_ == Type::Array; }
  bool isString() const { return t_ == Type::String; }
  bool isNumber() const { return t_ == Type::Number; }
  bool isBool() const { return t_ == Type::Bool; }

  // Object
  const Json& operator[](const std::string& key) const;  // null Json if missing / not an object
  const Json& operator[](const char* key) const { return (*this)[std::string(key)]; }
  bool has(const std::string& key) const;
  Json& set(const std::string& key, Json v);  // makes this an object if null; replaces existing key
  const std::vector<std::pair<std::string, Json>>& items() const { return obj_; }

  // Array
  size_t size() const;  // array length or object key count
  const Json& at(size_t i) const;  // null Json if out of range
  Json& push(Json v);  // makes this an array if null
  const std::vector<Json>& elements() const { return arr_; }

  // Values with fallbacks (lenient: "1"/1/true all read as true; numbers read as strings)
  std::string str(const std::string& def = "") const;
  double num(double def = 0) const;
  int64_t i64(int64_t def = 0) const;
  int integer(int def = 0) const { return int(i64(def)); }
  bool boolean(bool def = false) const;

 private:
  void dumpTo(std::string& out, bool pretty, int indent) const;
  Type t_ = Type::Null;
  bool b_ = false;
  double n_ = 0;
  std::string s_;
  std::vector<Json> arr_;
  std::vector<std::pair<std::string, Json>> obj_;
};

}  // namespace wd
