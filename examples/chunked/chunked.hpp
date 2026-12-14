#pragma once

#include "chunked_contract.hpp"
#include "styx_feed.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string_view>
#include <variant>
#include <vector>

namespace chunked_example {

namespace cs = styx::chunked;

enum class Result : std::uint8_t { done, failed, more };

class Parser {
 public:
  explicit Parser(std::span<const std::uint8_t> in) : in_(in) {}

  Result run(std::vector<std::uint8_t>& body) {
    for (;;) {
      const std::size_t zeros = skip_while([](std::uint8_t b) { return b == '0'; });
      const std::size_t digits = skip_while(is_hex);
      if (zeros + digits == 0) return at_end() ? Result::more : Result::failed;
      if (digits > 16) return Result::failed;
      std::uint64_t n = 0;
      for (std::size_t i = pos_ - digits; i < pos_; ++i) n = n * 16U + hex_val(in_[i]);
      if (n >= (std::uint64_t{1} << 63U)) return Result::failed;
      if (const auto r = extensions(); r != Result::done) return r;
      if (const auto r = crlf(); r != Result::done) return r;
      if (n == 0) return trailers();
      if (in_.size() - pos_ < n) return Result::more;
      body.insert(body.end(), in_.begin() + static_cast<std::ptrdiff_t>(pos_),
                  in_.begin() + static_cast<std::ptrdiff_t>(pos_ + n));
      pos_ += n;
#ifdef CHUNKED_BARE_LF_MUTANT
      if (!at_end() && in_[pos_] == '\n') {
        ++pos_;
        continue;
      }
#endif
      if (const auto r = crlf(); r != Result::done) return r;
    }
  }

  [[nodiscard]] std::size_t pos() const { return pos_; }

 private:
  static bool is_hex(std::uint8_t b) {
    return (b >= '0' && b <= '9') || (b >= 'a' && b <= 'f') || (b >= 'A' && b <= 'F');
  }
  static std::uint64_t hex_val(std::uint8_t b) {
    if (b <= '9') return b - std::uint64_t{'0'};
    if (b <= 'F') return b - std::uint64_t{'A'} + 10U;
    return b - std::uint64_t{'a'} + 10U;
  }
  static bool is_tchar(std::uint8_t b) {
    if ((b >= '0' && b <= '9') || (b >= 'a' && b <= 'z') || (b >= 'A' && b <= 'Z')) return true;
    for (const char c : std::string_view("!#$%&'*+-.^_`|~")) {
      if (b == static_cast<std::uint8_t>(c)) return true;
    }
    return false;
  }
  static bool is_ws(std::uint8_t b) { return b == ' ' || b == '\t'; }
  static bool is_value(std::uint8_t b) {
#ifdef CHUNKED_CTL_MUTANT
    if (b == 0) return true;
#endif
    return is_ws(b) || (b >= 0x21 && b != 0x7F);
  }

  [[nodiscard]] bool at_end() const { return pos_ >= in_.size(); }

  template <class P>
  std::size_t skip_while(P p) {
    const std::size_t start = pos_;
    while (!at_end() && p(in_[pos_])) ++pos_;
    return pos_ - start;
  }

  Result crlf() {
    if (at_end()) return Result::more;
    if (in_[pos_] != '\r') return Result::failed;
    if (pos_ + 1 >= in_.size()) return Result::more;
    if (in_[pos_ + 1] != '\n') return Result::failed;
    pos_ += 2;
    return Result::done;
  }

  Result quoted() {
    ++pos_;
    for (;;) {
      if (at_end()) return Result::more;
      const std::uint8_t b = in_[pos_++];
      if (b == '"') return Result::done;
      if (b == '\\') {
        if (at_end()) return Result::more;
        if (!is_value(in_[pos_++])) return Result::failed;
      } else if (!is_value(b)) {
        return Result::failed;
      }
    }
  }

  Result extensions() {
    for (;;) {
      const std::size_t start = pos_;
      skip_while(is_ws);
      if (at_end()) return Result::more;
      if (in_[pos_] != ';') {
        pos_ = start;
        return Result::done;
      }
      ++pos_;
      skip_while(is_ws);
      if (skip_while(is_tchar) == 0) return at_end() ? Result::more : Result::failed;
      const std::size_t name_end = pos_;
      skip_while(is_ws);
      if (at_end()) return Result::more;
      if (in_[pos_] != '=') {
        pos_ = name_end;
        continue;
      }
      ++pos_;
      skip_while(is_ws);
      if (at_end()) return Result::more;
      if (in_[pos_] == '"') {
        if (const auto r = quoted(); r != Result::done) return r;
      } else if (skip_while(is_tchar) == 0) {
        return at_end() ? Result::more : Result::failed;
      }
    }
  }

  Result trailers() {
    for (;;) {
      if (at_end()) return Result::more;
      if (in_[pos_] == '\r') return crlf();
      if (skip_while(is_tchar) == 0) return Result::failed;
      if (at_end()) return Result::more;
      if (in_[pos_++] != ':') return Result::failed;
      skip_while(is_value);
      if (const auto r = crlf(); r != Result::done) return r;
    }
  }

  std::span<const std::uint8_t> in_;
  std::size_t pos_ = 0;
};

class Decoder {
 public:
  [[nodiscard]] static std::expected<Decoder, std::monostate> create(const std::monostate&) { return Decoder{}; }

  [[nodiscard]] cs::Reply step(const cs::Op& op) {
    const auto& d = std::get<cs::OpDecode>(op);
    const std::vector<std::uint8_t> wire = cs::spec_input(op);
    std::vector<std::uint8_t> seen;
    for (const std::span<const std::uint8_t> piece : styx::feed::pieces(wire, d.cuts)) {
      seen.insert(seen.end(), piece.begin(), piece.end());
      std::vector<std::uint8_t> body;
      Parser p(seen);
      const Result r = p.run(body);
      if (r == Result::failed) return cs::ReplyResult{cs::Status::failed, {}, {}};
      if (r == Result::done) {
        std::vector<std::uint8_t> rest(wire.begin() + static_cast<std::ptrdiff_t>(p.pos()), wire.end());
        return cs::ReplyResult{cs::Status::done, body, rest};
      }
    }
    return cs::ReplyResult{cs::Status::incomplete, {}, {}};
  }

  [[nodiscard]] std::monostate observe() const { return {}; }
};

}
