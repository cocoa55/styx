#include "ring_buffer.hpp"
#include "ring_buffer_harness.hpp"

#include <cstdio>
#include <cstdlib>

int main() try {
  using namespace styx::ring_buffer;
  const int golden = run_golden_tests();
  const int mutation = run_mutation_tests();
  const int traces = run_trace_tests<RingBuffer>();
  const int failures = golden + mutation + traces;
  if (failures != 0) {
    std::fprintf(stderr, "styx m2: %d mismatch(es) (golden %d, mutation %d, trace %d)\n", failures,
                 golden, mutation, traces);
    return EXIT_FAILURE;
  }
  std::printf("styx m2: golden, mutation and trace conformance pass\n");
  return EXIT_SUCCESS;
} catch (...) {
  std::fputs("styx m2: unexpected exception\n", stderr);
  return EXIT_FAILURE;
}
