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
    const std::uint64_t pick = rng.next_u64() % 4U;
    if (pick == 0U) return static_cast<T>(static_cast<U>(rng.next_u64() % 17U));
    if (pick == 1U) {
      constexpr std::array<T, 5> edges{T{0}, T{1}, std::numeric_limits<T>::max(),
                                       std::numeric_limits<T>::min(), static_cast<T>(~U{0})};
      return edges[static_cast<std::size_t>(rng.next_u64() % edges.size())];
    }
    return static_cast<T>(static_cast<U>(rng.next_u64()));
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
    return arbitrary_at(static_cast<std::size_t>(rng.next_u64() % sizeof...(Ts)), rng,
                        std::index_sequence_for<Ts...>{});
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
