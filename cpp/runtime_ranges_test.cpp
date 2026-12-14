#include "../StyxCodegen/runtime.hpp"

#include <cstdint>
#include <cstdio>
#include <optional>
#include <variant>
#include <vector>

namespace {

struct Word {
  std::uint8_t len{};
};

}

template <>
struct styx::Ranges<Word> {
  static bool ok(const Word& w) { return w.len >= 1 && w.len <= 6; }
};

int main() try {
  using Words = std::vector<Word>;
  const bool fine = styx::Ranges<Words>::ok(Words{Word{1}, Word{6}});
  const bool nested_bad = styx::Ranges<std::vector<Words>>::ok(std::vector<Words>{Words{Word{3}}, Words{Word{0}}});
  const bool optional_bad = styx::Ranges<std::optional<Words>>::ok(Words{Word{7}});
  const bool variant_bad = styx::Ranges<std::variant<Words, int>>::ok(Words{Word{0}});
  if (!fine || nested_bad || optional_bad || variant_bad) {
    std::fprintf(stderr, "Ranges does not check list elements\n");
    return 1;
  }
  return 0;
} catch (...) {
  std::fprintf(stderr, "unexpected exception\n");
  return 1;
}
