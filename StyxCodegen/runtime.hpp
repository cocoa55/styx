#ifndef STYX_HARNESS_RUNTIME_HPP
#define STYX_HARNESS_RUNTIME_HPP

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace styx {

class ByteCursor {
 public:
  explicit ByteCursor(std::span<const std::uint8_t> bytes) noexcept : bytes_(bytes) {}

  [[nodiscard]] std::optional<std::uint8_t> read_u8() noexcept {
    if (pos_ >= bytes_.size()) return std::nullopt;
    return bytes_[pos_++];
  }

  [[nodiscard]] bool at_end() const noexcept { return pos_ == bytes_.size(); }

 private:
  std::span<const std::uint8_t> bytes_;
  std::size_t pos_ = 0;
};

template <class T>
struct Codec;

template <class T>
struct Ranges {
  static bool ok(const T& value) {
    static_cast<void>(value);
    return true;
  }
};

template <class T>
struct Ranges<std::optional<T>> {
  static bool ok(const std::optional<T>& value) { return !value || Ranges<T>::ok(*value); }
};

template <class T>
struct Ranges<std::vector<T>> {
  static bool ok(const std::vector<T>& value) {
    for (const auto& item : value) {
      if (!Ranges<T>::ok(item)) return false;
    }
    return true;
  }
};

template <class... Ts>
struct Ranges<std::variant<Ts...>> {
  static bool ok(const std::variant<Ts...>& value) {
    return std::visit([](const auto& alt) { return Ranges<std::decay_t<decltype(alt)>>::ok(alt); }, value);
  }
};

template <class T>
struct Candidates {
  static std::vector<T> of(const T& value) {
    static_cast<void>(value);
    return {};
  }
};

template <class T>
struct Candidates<std::optional<T>> {
  static std::vector<std::optional<T>> of(const std::optional<T>& value) {
    std::vector<std::optional<T>> out;
    if (!value) return out;
    out.emplace_back(std::nullopt);
    for (auto&& c : Candidates<T>::of(*value)) out.emplace_back(c);
    return out;
  }
};

template <class T>
struct Candidates<std::vector<T>> {
  static std::vector<std::vector<T>> of(const std::vector<T>& value) {
    std::vector<std::vector<T>> out;
    const std::size_t n = value.size();
    if (n > 1) {
      const auto mid = value.begin() + static_cast<std::ptrdiff_t>(n / 2);
      out.emplace_back(mid, value.end());
      out.emplace_back(value.begin(), mid);
    }
    for (std::size_t i = 0; i < n; ++i) {
      std::vector<T> fewer = value;
      fewer.erase(fewer.begin() + static_cast<std::ptrdiff_t>(i));
      out.push_back(fewer);
    }
    for (std::size_t i = 0; i < n; ++i) {
      for (auto&& c : Candidates<T>::of(value[i])) {
        std::vector<T> changed = value;
        changed[i] = c;
        out.push_back(changed);
      }
    }
    return out;
  }
};

template <class T>
struct Simpler {
  static std::vector<T> of(const T& value) {
    static_cast<void>(value);
    return {};
  }
};

template <class... Ts>
struct Candidates<std::variant<Ts...>> {
  static std::vector<std::variant<Ts...>> of(const std::variant<Ts...>& value) {
    std::vector<std::variant<Ts...>> out = Simpler<std::variant<Ts...>>::of(value);
    std::visit(
        [&out](const auto& alt) {
          for (auto&& c : Candidates<std::decay_t<decltype(alt)>>::of(alt)) out.emplace_back(c);
        },
        value);
    return out;
  }
};

template <class T, class R>
[[nodiscard]] T arbitrary_in(R& rng, T lo, T hi) {
  using U = std::make_unsigned_t<T>;
  const U span = static_cast<U>(static_cast<U>(hi) - static_cast<U>(lo));
  const std::uint64_t pick = rng.next_u64() % 4U;
  if (pick == 0U) return lo;
  if (pick == 1U) return hi;
  const std::uint64_t raw = rng.next_u64();
  if (span == std::numeric_limits<U>::max()) return static_cast<T>(static_cast<U>(raw));
  return static_cast<T>(static_cast<U>(static_cast<U>(lo) + static_cast<U>(raw % (std::uint64_t{span} + 1U))));
}

template <class T, std::size_t N, class R, class F>
[[nodiscard]] T arbitrary_favored(R& rng, const std::array<T, N>& favored, F otherwise) {
  if (rng.next_u64() % 4U == 0U) return favored[static_cast<std::size_t>(rng.next_u64() % N)];
  return otherwise();
}

template <class T>
struct Weights;

template <class R, std::size_t N>
[[nodiscard]] std::size_t weighted_pick(R& rng, const std::array<std::uint32_t, N>& weights) {
  std::uint64_t total = 0;
  for (const std::uint32_t w : weights) total += w;
  std::uint64_t left = rng.next_u64() % total;
  std::size_t i = 0;
  while (left >= weights[i]) left -= weights[i++];
  return i;
}

template <class T>
  requires(std::integral<T> && !std::same_as<T, bool>)
struct Codec<T> {
  using U = std::make_unsigned_t<T>;

  static void encode(std::vector<std::uint8_t>& out, T value) {
    const auto bits = static_cast<U>(value);
    for (std::size_t i = 0; i < sizeof(T); ++i) {
      out.push_back(static_cast<std::uint8_t>(bits >> (8U * i)));
    }
  }

  static std::optional<T> decode(ByteCursor& in) {
    U bits = 0;
    for (std::size_t i = 0; i < sizeof(T); ++i) {
      const auto byte = in.read_u8();
      if (!byte) return std::nullopt;
      bits = static_cast<U>(bits | static_cast<U>(static_cast<U>(*byte) << (8U * i)));
    }
    return static_cast<T>(bits);
  }

  template <class R>
  static T arbitrary(R& rng) {
    const std::uint64_t pick = rng.next_u64() % 10U;
    T value{};
    if constexpr (requires(R& r) { r.pool_pick(); }) {
      if (pick < 4U) {
        if (const auto reused = rng.pool_pick()) {
          return static_cast<T>(static_cast<U>(*reused));
        }
      }
    }
    if (pick < 7U) {
      value = static_cast<T>(static_cast<U>(rng.next_u64() % 8U));
    } else if (pick < 9U) {
      constexpr std::array<T, 5> edges{T{0}, T{1}, std::numeric_limits<T>::max(),
                                       std::numeric_limits<T>::min(), static_cast<T>(~U{0})};
      value = edges[static_cast<std::size_t>(rng.next_u64() % edges.size())];
    } else {
      value = static_cast<T>(static_cast<U>(rng.next_u64()));
    }
    if constexpr (requires(R& r, std::uint64_t v) { r.pool_remember(v); }) {
      rng.pool_remember(static_cast<std::uint64_t>(static_cast<U>(value)));
    }
    return value;
  }
};

template <>
struct Codec<bool> {
  static void encode(std::vector<std::uint8_t>& out, bool value) {
    out.push_back(value ? std::uint8_t{1} : std::uint8_t{0});
  }

  static std::optional<bool> decode(ByteCursor& in) {
    const auto byte = in.read_u8();
    if (!byte || *byte > 1U) return std::nullopt;
    return *byte == 1U;
  }

  template <class R>
  static bool arbitrary(R& rng) {
    return (rng.next_u64() & 1U) != 0U;
  }
};

template <>
struct Codec<std::monostate> {
  static void encode(std::vector<std::uint8_t>& out, std::monostate value) {
    static_cast<void>(out);
    static_cast<void>(value);
  }

  static std::optional<std::monostate> decode(ByteCursor& in) {
    static_cast<void>(in);
    return std::monostate{};
  }

  template <class R>
  static std::monostate arbitrary(R& rng) {
    static_cast<void>(rng);
    return std::monostate{};
  }
};

template <class T>
struct Codec<std::optional<T>> {
  static void encode(std::vector<std::uint8_t>& out, const std::optional<T>& value) {
    if (!value) {
      out.push_back(0);
      return;
    }
    out.push_back(1);
    Codec<T>::encode(out, *value);
  }

  static std::optional<std::optional<T>> decode(ByteCursor& in) {
    const auto tag = in.read_u8();
    if (!tag) return std::nullopt;
    if (*tag == 0U) return std::optional<T>{};
    if (*tag != 1U) return std::nullopt;
    auto inner = Codec<T>::decode(in);
    if (!inner) return std::nullopt;
    return std::optional<std::optional<T>>{std::in_place, std::move(inner)};
  }

  template <class R>
  static std::optional<T> arbitrary(R& rng) {
    if (rng.next_u64() % 4U == 0U) return std::nullopt;
    return Codec<T>::arbitrary(rng);
  }
};

template <class T, class E>
struct Codec<std::expected<T, E>> {
  static void encode(std::vector<std::uint8_t>& out, const std::expected<T, E>& value) {
    if (value) {
      out.push_back(0);
      Codec<T>::encode(out, *value);
    } else {
      out.push_back(1);
      Codec<E>::encode(out, value.error());
    }
  }

  static std::optional<std::expected<T, E>> decode(ByteCursor& in) {
    const auto tag = in.read_u8();
    if (!tag || *tag > 1U) return std::nullopt;
    if (*tag == 0U) {
      auto ok = Codec<T>::decode(in);
      if (!ok) return std::nullopt;
      return std::expected<T, E>{std::move(*ok)};
    }
    auto err = Codec<E>::decode(in);
    if (!err) return std::nullopt;
    return std::expected<T, E>{std::unexpect, std::move(*err)};
  }

  template <class R>
  static std::expected<T, E> arbitrary(R& rng) {
    if ((rng.next_u64() & 1U) != 0U) return std::expected<T, E>{std::unexpect, Codec<E>::arbitrary(rng)};
    return std::expected<T, E>{Codec<T>::arbitrary(rng)};
  }
};

template <class E>
struct Codec<std::expected<void, E>> {
  static void encode(std::vector<std::uint8_t>& out, const std::expected<void, E>& value) {
    if (value) {
      out.push_back(0);
    } else {
      out.push_back(1);
      Codec<E>::encode(out, value.error());
    }
  }

  static std::optional<std::expected<void, E>> decode(ByteCursor& in) {
    const auto tag = in.read_u8();
    if (!tag || *tag > 1U) return std::nullopt;
    if (*tag == 0U) return std::expected<void, E>{};
    auto err = Codec<E>::decode(in);
    if (!err) return std::nullopt;
    return std::expected<void, E>{std::unexpect, std::move(*err)};
  }

  template <class R>
  static std::expected<void, E> arbitrary(R& rng) {
    if ((rng.next_u64() & 1U) != 0U) return std::expected<void, E>{std::unexpect, Codec<E>::arbitrary(rng)};
    return std::expected<void, E>{};
  }
};

template <class... Ts>
struct Codec<std::variant<Ts...>> {
  using V = std::variant<Ts...>;
  static_assert(sizeof...(Ts) <= 256U);

  static void encode(std::vector<std::uint8_t>& out, const V& value) {
    out.push_back(static_cast<std::uint8_t>(value.index()));
    std::visit([&out](const auto& alt) { Codec<std::decay_t<decltype(alt)>>::encode(out, alt); }, value);
  }

  static std::optional<V> decode(ByteCursor& in) {
    const auto tag = in.read_u8();
    if (!tag || *tag >= sizeof...(Ts)) return std::nullopt;
    return decode_at(*tag, in, std::index_sequence_for<Ts...>{});
  }

  template <class R>
  static V arbitrary(R& rng) {
    std::size_t tag = 0;
    if constexpr (requires { Weights<V>::values; }) {
      tag = weighted_pick(rng, Weights<V>::values);
    } else {
      tag = static_cast<std::size_t>(rng.next_u64() % sizeof...(Ts));
    }
    return arbitrary_at(tag, rng, std::index_sequence_for<Ts...>{});
  }

 private:
  template <std::size_t I>
  static std::optional<V> decode_alt(ByteCursor& in) {
    auto alt = Codec<std::variant_alternative_t<I, V>>::decode(in);
    if (!alt) return std::nullopt;
    return V{std::in_place_index<I>, std::move(*alt)};
  }

  template <std::size_t... I>
  static std::optional<V> decode_at(std::size_t tag, ByteCursor& in, std::index_sequence<I...>) {
    std::optional<V> result;
    static_cast<void>(((tag == I ? (result = decode_alt<I>(in), true) : false) || ...));
    return result;
  }

  template <class R, std::size_t... I>
  static V arbitrary_at(std::size_t tag, R& rng, std::index_sequence<I...>) {
    std::optional<V> result;
    static_cast<void>(
        ((tag == I ? (result.emplace(std::in_place_index<I>,
                                     Codec<std::variant_alternative_t<I, V>>::arbitrary(rng)),
                      true)
                   : false) ||
         ...));
    return *std::move(result);
  }
};

inline constexpr std::uint32_t kChunkMax = 0xffffffffU;

template <class R>
[[nodiscard]] std::size_t arbitrary_length(R& rng) {
  if (rng.next_u64() % 8U == 0U) return static_cast<std::size_t>(rng.next_u64() % 33U);
  return static_cast<std::size_t>(rng.next_u64() % 5U);
}

inline thread_local bool g_shape_encoding = false;

template <class T>
struct Codec<std::vector<T>> {
  static void encode(std::vector<std::uint8_t>& out, const std::vector<T>& value) {
    if (g_shape_encoding) {
      out.push_back(value.empty() ? 0U : 1U);
      return;
    }
    std::size_t i = 0;
    while (value.size() - i >= kChunkMax) {
      Codec<std::uint32_t>::encode(out, kChunkMax);
      for (const std::size_t end = i + kChunkMax; i < end; ++i) Codec<T>::encode(out, value[i]);
    }
    Codec<std::uint32_t>::encode(out, static_cast<std::uint32_t>(value.size() - i));
    for (; i < value.size(); ++i) Codec<T>::encode(out, value[i]);
  }

  static std::optional<std::vector<T>> decode(ByteCursor& in) {
    std::vector<T> items;
    for (;;) {
      const auto count = Codec<std::uint32_t>::decode(in);
      if (!count) return std::nullopt;
      for (std::uint32_t k = 0; k < *count; ++k) {
        auto item = Codec<T>::decode(in);
        if (!item) return std::nullopt;
        items.push_back(std::move(*item));
      }
      if (*count != kChunkMax) return items;
    }
  }

  template <class R>
  static std::vector<T> arbitrary(R& rng) {
    const std::size_t n = arbitrary_length(rng);
    std::vector<T> items;
    items.reserve(n);
    for (std::size_t i = 0; i < n; ++i) items.push_back(Codec<T>::arbitrary(rng));
    return items;
  }
};

template <class V, class R>
[[nodiscard]] V arbitrary_sized(R& rng, std::uint32_t lo, std::uint32_t hi) {
  const std::size_t n = arbitrary_in<std::uint32_t>(rng, lo, hi);
  V items;
  items.reserve(n);
  for (std::size_t i = 0; i < n; ++i) items.push_back(Codec<typename V::value_type>::arbitrary(rng));
  return items;
}

[[nodiscard]] inline bool valid_utf8(const std::vector<std::uint8_t>& bytes) noexcept {
  std::size_t i = 0;
  while (i < bytes.size()) {
    const std::uint8_t lead = bytes[i];
    std::size_t tail = 0;
    std::uint8_t lo = 0x80U;
    std::uint8_t hi = 0xbfU;
    if (lead < 0x80U) {
      ++i;
      continue;
    }
    if (lead >= 0xc2U && lead <= 0xdfU) {
      tail = 1;
    } else if (lead >= 0xe0U && lead <= 0xefU) {
      tail = 2;
      if (lead == 0xe0U) lo = 0xa0U;
      if (lead == 0xedU) hi = 0x9fU;
    } else if (lead >= 0xf0U && lead <= 0xf4U) {
      tail = 3;
      if (lead == 0xf0U) lo = 0x90U;
      if (lead == 0xf4U) hi = 0x8fU;
    } else {
      return false;
    }
    if (bytes.size() - i - 1 < tail) return false;
    for (std::size_t k = 1; k <= tail; ++k) {
      const std::uint8_t b = bytes[i + k];
      if (b < (k == 1 ? lo : std::uint8_t{0x80U}) || b > (k == 1 ? hi : std::uint8_t{0xbfU})) return false;
    }
    i += tail + 1;
  }
  return true;
}

inline void append_utf8(std::string& out, std::uint32_t cp) {
  const auto put = [&out](std::uint32_t b) { out.push_back(static_cast<char>(static_cast<std::uint8_t>(b))); };
  if (cp < 0x80U) {
    put(cp);
  } else if (cp < 0x800U) {
    put(0xc0U | (cp >> 6U));
    put(0x80U | (cp & 0x3fU));
  } else if (cp < 0x10000U) {
    put(0xe0U | (cp >> 12U));
    put(0x80U | ((cp >> 6U) & 0x3fU));
    put(0x80U | (cp & 0x3fU));
  } else {
    put(0xf0U | (cp >> 18U));
    put(0x80U | ((cp >> 12U) & 0x3fU));
    put(0x80U | ((cp >> 6U) & 0x3fU));
    put(0x80U | (cp & 0x3fU));
  }
}

template <>
struct Codec<std::string> {
  static void encode(std::vector<std::uint8_t>& out, const std::string& value) {
    std::vector<std::uint8_t> bytes;
    bytes.reserve(value.size());
    for (const char c : value) bytes.push_back(static_cast<std::uint8_t>(c));
    Codec<std::vector<std::uint8_t>>::encode(out, bytes);
  }

  static std::optional<std::string> decode(ByteCursor& in) {
    const auto bytes = Codec<std::vector<std::uint8_t>>::decode(in);
    if (!bytes || !valid_utf8(*bytes)) return std::nullopt;
    std::string text;
    text.reserve(bytes->size());
    for (const std::uint8_t b : *bytes) text.push_back(static_cast<char>(b));
    return text;
  }

  template <class R>
  static std::string arbitrary(R& rng) {
    constexpr std::array<std::uint32_t, 8> picks{0x61U, 0x7aU, 0x20U, 0x00U, 0xe9U, 0x20acU, 0x1d11eU, 0x7fU};
    const std::size_t n = arbitrary_length(rng);
    std::string text;
    for (std::size_t i = 0; i < n; ++i) {
      const std::uint64_t mode = rng.next_u64() % 4U;
      std::uint32_t cp = 0x61U + static_cast<std::uint32_t>(rng.next_u64() % 26U);
      if (mode == 1U) cp = picks[static_cast<std::size_t>(rng.next_u64() % picks.size())];
      if (mode == 2U) {
        cp = static_cast<std::uint32_t>(rng.next_u64() % 0x110000U);
        if (cp >= 0xd800U && cp <= 0xdfffU) cp -= 0x800U;
      }
      append_utf8(text, cp);
    }
    return text;
  }
};

template <class T>
[[nodiscard]] std::vector<std::uint8_t> encode_bytes(const T& value) {
  std::vector<std::uint8_t> out;
  Codec<T>::encode(out, value);
  return out;
}

template <class T>
[[nodiscard]] std::optional<T> decode_all(std::span<const std::uint8_t> bytes) {
  ByteCursor in(bytes);
  auto value = Codec<T>::decode(in);
  if (!value || !in.at_end()) return std::nullopt;
  return value;
}

template <class T>
struct Label {
  static std::string of(const T& value) {
    static_cast<void>(value);
    return "op";
  }
};

template <class... Ts>
struct Label<std::variant<Ts...>> {
  static std::string of(const std::variant<Ts...>& value) {
    return std::visit([](const auto& alt) { return Label<std::decay_t<decltype(alt)>>::of(alt); }, value);
  }
};

template <class T>
struct Sketch {
  static std::string of(const T& value) {
    static_cast<void>(value);
    return "_";
  }
};

template <>
struct Sketch<bool> {
  static std::string of(bool value) { return value ? "true" : "false"; }
};

template <>
struct Sketch<std::string> {
  static std::string of(const std::string& value) { return value.empty() ? "empty" : "nonempty"; }
};

template <class T>
struct Sketch<std::vector<T>> {
  static std::string of(const std::vector<T>& value) { return value.empty() ? "empty" : "nonempty"; }
};

template <class T>
struct Sketch<std::optional<T>> {
  static std::string of(const std::optional<T>& value) {
    return value ? "some(" + Sketch<T>::of(*value) + ")" : "none";
  }
};

template <class T, class E>
struct Sketch<std::expected<T, E>> {
  static std::string of(const std::expected<T, E>& value) {
    if (!value) return "error(" + Sketch<E>::of(value.error()) + ")";
    if constexpr (std::is_void_v<T>) {
      return "ok";
    } else {
      return "ok(" + Sketch<T>::of(*value) + ")";
    }
  }
};

template <class... Ts>
struct Sketch<std::variant<Ts...>> {
  static std::string of(const std::variant<Ts...>& value) {
    return std::visit([](const auto& alt) { return Sketch<std::decay_t<decltype(alt)>>::of(alt); }, value);
  }
};

template <class T>
struct Diff {
  static void of(const std::string& path, const T& spec, const T& impl, std::vector<std::string>& out) {
    if (encode_bytes(spec) == encode_bytes(impl)) return;
    const std::string want = Sketch<T>::of(spec);
    const std::string got = Sketch<T>::of(impl);
    out.push_back(want == got ? path : path + " (spec " + want + ", impl " + got + ")");
  }
};

template <class T>
struct Diff<std::optional<T>> {
  static void of(const std::string& path, const std::optional<T>& spec, const std::optional<T>& impl,
                 std::vector<std::string>& out) {
    if (spec && impl) {
      Diff<T>::of(path, *spec, *impl, out);
    } else if (spec || impl) {
      out.push_back(path + " (spec " + Sketch<std::optional<T>>::of(spec) + ", impl " + Sketch<std::optional<T>>::of(impl) + ")");
    }
  }
};

template <class T, class E>
struct Diff<std::expected<T, E>> {
  static void of(const std::string& path, const std::expected<T, E>& spec, const std::expected<T, E>& impl,
                 std::vector<std::string>& out) {
    if (spec.has_value() != impl.has_value()) {
      out.push_back(path + " (spec " + Sketch<std::expected<T, E>>::of(spec) + ", impl " + Sketch<std::expected<T, E>>::of(impl) + ")");
    } else if (!spec) {
      Diff<E>::of(path, spec.error(), impl.error(), out);
    } else if constexpr (!std::is_void_v<T>) {
      Diff<T>::of(path, *spec, *impl, out);
    }
  }
};

template <class... Ts>
struct Diff<std::variant<Ts...>> {
  static void of(const std::string& path, const std::variant<Ts...>& spec, const std::variant<Ts...>& impl,
                 std::vector<std::string>& out) {
    if (spec.index() != impl.index()) {
      out.push_back(path + " (spec " + Sketch<std::variant<Ts...>>::of(spec) + ", impl " + Sketch<std::variant<Ts...>>::of(impl) + ")");
      return;
    }
    std::visit(
        [&](const auto& want) {
          using Alt = std::decay_t<decltype(want)>;
          Diff<Alt>::of(path, want, std::get<Alt>(impl), out);
        },
        spec);
  }
};

inline void report(std::string_view kind, std::string_view label) {
  std::fprintf(stderr, "styx %.*s FAILED: %.*s\n", static_cast<int>(kind.size()), kind.data(),
               static_cast<int>(label.size()), label.data());
}

template <class T>
[[nodiscard]] int check_golden(std::string_view label, const T& value,
                               const std::vector<std::uint8_t>& bytes) {
  const bool ok = encode_bytes(value) == bytes && decode_all<T>(bytes) == value;
  if (!ok) report("golden", label);
  return ok ? 0 : 1;
}

struct MutantRow {
  std::uint32_t input;
  std::uint32_t input_len;
  std::uint32_t reencoded;
  std::uint32_t reencoded_len;
  bool accepted;
};

struct TraceRow {
  std::uint32_t trace;
  std::uint32_t trace_len;
  std::uint32_t transcript;
  std::uint32_t transcript_len;
};

template <std::size_t N>
[[nodiscard]] std::vector<std::uint8_t> slice(const std::array<std::uint8_t, N>& blob, std::uint32_t off,
                                              std::uint32_t len) {
  const auto first = blob.begin() + static_cast<std::ptrdiff_t>(off);
  return {first, first + static_cast<std::ptrdiff_t>(len)};
}

template <class T, std::size_t N, std::size_t M>
[[nodiscard]] int check_mutants(std::string_view label, const std::array<std::uint8_t, N>& blob,
                                const std::array<MutantRow, M>& rows) {
  int failures = 0;
  for (std::size_t i = 0; i < rows.size(); ++i) {
    const MutantRow& row = rows[i];
    const auto decoded = decode_all<T>(slice(blob, row.input, row.input_len));
    const bool ok = row.accepted ? decoded && encode_bytes(*decoded) == slice(blob, row.reencoded, row.reencoded_len)
                                 : !decoded;
    if (!ok) {
      report("mutant", std::string(label) + "/m" + std::to_string(i));
      ++failures;
    }
  }
  return failures;
}

template <std::size_t N, std::size_t M, class F>
[[nodiscard]] int check_traces(const std::array<std::uint8_t, N>& blob, const std::array<TraceRow, M>& rows, F run) {
  int failures = 0;
  for (std::size_t i = 0; i < rows.size(); ++i) {
    const TraceRow& row = rows[i];
    const auto trace = slice(blob, row.trace, row.trace_len);
    const auto got = run(std::span<const std::uint8_t>(trace));
    if (!got || *got != slice(blob, row.transcript, row.transcript_len)) {
      report("trace", "trace" + std::to_string(i));
      ++failures;
    }
  }
  return failures;
}

}

#endif
