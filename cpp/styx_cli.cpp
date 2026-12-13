#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

extern "C" char** environ;

namespace {

namespace fs = std::filesystem;

constexpr int kGateFailed = 3;
constexpr int kUsage = 64;

struct Options {
  std::string spec;
  std::string impl;
  std::string type;
  std::string backend = "prng";
  std::string runs = "10000";
  std::string seed = "0";
  std::string max_ops = "64";
  std::optional<std::string> work;
  std::vector<std::string> defines;
  std::vector<std::string> includes;
};

int run(const std::vector<std::string>& argv, const std::optional<std::string>& cwd = std::nullopt,
        const std::vector<std::string>& extra_env = {}) {
  std::vector<std::string> owned = argv;
  std::vector<char*> args;
  args.reserve(owned.size() + 1);
  for (auto& a : owned) args.push_back(a.data());
  args.push_back(nullptr);
  std::vector<std::string> env_owned = extra_env;
  std::vector<char*> env;
  std::size_t env_count = 0;
  for (char** e = environ; *e != nullptr; ++e) ++env_count;
  env.reserve(env_owned.size() + env_count + 1);
  for (auto& e : env_owned) env.push_back(e.data());
  for (char** e = environ; *e != nullptr; ++e) env.push_back(*e);
  env.push_back(nullptr);
  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  if (cwd) posix_spawn_file_actions_addchdir_np(&actions, cwd->c_str());
  pid_t pid = 0;
  const int rc = posix_spawnp(&pid, args[0], &actions, nullptr, args.data(), env.data());
  posix_spawn_file_actions_destroy(&actions);
  if (rc != 0) {
    std::fprintf(stderr, "styx: cannot run %s\n", argv[0].c_str());
    return 127;
  }
  int status = 0;
  if (waitpid(pid, &status, 0) != pid) return 127;
  if (WIFEXITED(status)) return WEXITSTATUS(status);
  return 128 + WTERMSIG(status);
}

std::string snake_name(const std::string& spec) {
  const auto last = spec.rfind('.');
  const std::string prefix = last == std::string::npos ? spec : spec.substr(0, last);
  const auto dot = prefix.rfind('.');
  const std::string base = dot == std::string::npos ? prefix : prefix.substr(dot + 1);
  std::string out;
  for (std::size_t i = 0; i < base.size(); ++i) {
    const auto c = static_cast<unsigned char>(base[i]);
    if (std::isupper(c) != 0) {
      if (i != 0) out.push_back('_');
      out.push_back(static_cast<char>(std::tolower(c)));
    } else {
      out.push_back(base[i]);
    }
  }
  return out;
}

void write_text(const fs::path& path, const std::string& text) {
  std::ofstream out(path, std::ios::trunc);
  out << text;
}

bool gate(int n, const char* what, int rc) {
  std::printf("styx gate %d/4 %s: %s\n", n, what, rc == 0 ? "ok" : "FAILED");
  std::fflush(stdout);
  return rc == 0;
}

std::vector<std::string> common_flags(const Options& o, const fs::path& gen, const fs::path& impl_dir) {
  std::vector<std::string> flags{"-std=c++23", "-stdlib=libc++", "-Wall", "-Wextra", "-Werror",
                                 "-I" + gen.string(), "-I" + impl_dir.string(),
                                 std::string("-I") + STYX_SOURCE_DIR + "/cpp",
                                 std::string("-I") + STYX_SOURCE_DIR + "/ffi"};
  for (const auto& d : o.defines) flags.push_back("-D" + d);
  for (const auto& dir : o.includes) {
    flags.emplace_back("-isystem");
    flags.push_back(fs::absolute(dir).string());
  }
  return flags;
}

std::optional<fs::path> first_crash(const fs::path& dir) {
  std::error_code ec;
  for (const auto& entry : fs::directory_iterator(dir, ec)) {
    const std::string name = entry.path().filename().string();
    if (name.starts_with("crash-") || name.starts_with("timeout-") || name.starts_with("oom-")) return entry.path();
  }
  return std::nullopt;
}

int check(const Options& o) {
  const std::string snake = snake_name(o.spec);
  const fs::path work = fs::absolute(o.work.value_or("styx-work/" + snake));
  const fs::path gen = work / "gen";
  const fs::path impl = fs::absolute(o.impl);
  const fs::path oracle = fs::path(STYX_BUILD_DIR) / ("libstyx_oracle_" + snake + ".so");
  fs::create_directories(work);
  if (!fs::exists(impl)) {
    std::fprintf(stderr, "styx: implementation header %s not found\n", impl.c_str());
    return kUsage;
  }
  if (!fs::exists(oracle)) {
    std::fprintf(stderr, "styx: no oracle library for %s (expected %s)\n", o.spec.c_str(), oracle.c_str());
    return kUsage;
  }

  int rc = run({STYX_LAKE, "build"}, STYX_SOURCE_DIR);
  if (rc == 0) rc = run({STYX_LAKE, "exe", "styx-codegen", o.spec, gen.string()}, STYX_SOURCE_DIR);
  if (!gate(1, "spec proof + audit", rc)) return kGateFailed;

  const fs::path contract_tu = work / "contract_check.cpp";
  write_text(contract_tu, "#include \"" + impl.string() + "\"\n#include \"" + snake + "_contract.hpp\"\n\n" +
                              "static_assert(styx::" + snake + "::Implementation<" + o.type + ">);\n");
  const auto flags = common_flags(o, gen, impl.parent_path());
  std::vector<std::string> compile{STYX_CXX, "-fsyntax-only", contract_tu.string()};
  compile.insert(compile.end(), flags.begin(), flags.end());
  if (!gate(2, "contract compile", run(compile))) return kGateFailed;

  std::vector<std::string> tidy{STYX_CLANG_TIDY, "--quiet", std::string("--config-file=") + STYX_SOURCE_DIR + "/.clang-tidy",
                                "--header-filter=.*", contract_tu.string(), "--"};
  tidy.insert(tidy.end(), flags.begin(), flags.end());
  if (!gate(3, "safe-subset lint", run(tidy))) return kGateFailed;

  const fs::path driver_tu = work / "driver.cpp";
  write_text(driver_tu,
             "#include \"" + impl.string() + "\"\n#include \"" + snake + "_harness.hpp\"\n#include \"styx_check.hpp\"\n\n" +
                 "using StyxHarness = styx::" + snake + "::Harness;\nusing StyxImpl = " + o.type + ";\n\n" +
                 "#if defined(STYX_LIBFUZZER)\n" +
                 "extern \"C\" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {\n" +
                 "  return styx::check::fuzz_one<StyxHarness, StyxImpl>(data, size, " + o.max_ops + ");\n}\n" +
                 "#else\nint main(int argc, char** argv) { return styx::check::main<StyxHarness, StyxImpl>(argc, argv); }\n#endif\n\n" +
                 "extern \"C\" const char* __asan_default_options() { return \"detect_leaks=0:alloc_dealloc_mismatch=0:exitcode=77\"; }\n" +
                 "extern \"C\" const char* __ubsan_default_options() { return \"halt_on_error=1:exitcode=78:print_stacktrace=1\"; }\n");
  const std::vector<std::string> san{"-O1", "-g", "-fno-omit-frame-pointer", "-fno-sanitize-recover=all", "-DSTYX_SANITIZED"};
  const std::vector<std::string> link{"-L" + std::string(STYX_BUILD_DIR), "-lstyx_oracle_" + snake,
                                      std::string("-Wl,-rpath,") + STYX_BUILD_DIR + ":" + STYX_LEAN_LIBDIR};
  const fs::path driver = work / "driver";
  std::vector<std::string> build{STYX_CXX, driver_tu.string(), "-o", driver.string(), "-fsanitize=address,undefined"};
  build.insert(build.end(), flags.begin(), flags.end());
  build.insert(build.end(), san.begin(), san.end());
  build.insert(build.end(), link.begin(), link.end());
  if (run(build) != 0) {
    gate(4, "differential fuzz", 1);
    return kGateFailed;
  }
  const fs::path artifact = work / "failure.trace";
  std::error_code ec;
  fs::remove(artifact, ec);

  if (o.backend == "prng") {
    rc = run({driver.string(), "--seed", o.seed, "--runs", o.runs, "--max-ops", o.max_ops, "--artifact", artifact.string()});
    if ((rc == 77 || rc == 78 || rc == 79) && fs::exists(artifact)) {
      static_cast<void>(run({driver.string(), "--shrink", artifact.string()}));
    }
  } else {
    const fs::path fuzzer = work / "fuzzer";
    std::vector<std::string> fbuild{STYX_CXX, driver_tu.string(), "-o", fuzzer.string(),
                                    "-fsanitize=fuzzer-no-link,address,undefined", "-DSTYX_LIBFUZZER"};
    fbuild.insert(fbuild.end(), flags.begin(), flags.end());
    fbuild.insert(fbuild.end(), san.begin(), san.end());
    fbuild.insert(fbuild.end(), link.begin(), link.end());
    fbuild.insert(fbuild.end(), {"-Wl,--whole-archive", STYX_FUZZER_RT, "-Wl,--no-whole-archive", STYX_LIBSTDCXX});
    if (run(fbuild) != 0) {
      gate(4, "differential fuzz", 1);
      return kGateFailed;
    }
    const fs::path corpus = work / "fuzz";
    fs::remove_all(corpus, ec);
    fs::create_directories(corpus);
    rc = run({fuzzer.string(), "-runs=" + o.runs, "-seed=" + o.seed, "-max_len=4096",
              "-artifact_prefix=" + corpus.string() + "/"});
    if (rc != 0) {
      const auto crash = first_crash(corpus);
      if (crash && run({fuzzer.string(), crash->string()}, std::nullopt, {"STYX_CONVERT_TO=" + artifact.string()}) == 0 &&
          fs::exists(artifact)) {
        rc = run({driver.string(), "--shrink", artifact.string()});
      }
      if (rc == 0) rc = 1;
    }
  }
  gate(4, "differential fuzz", rc);
  const fs::path minimal = artifact.string() + ".min";
  if (rc != 0 && fs::exists(minimal)) {
    const fs::path transcript = artifact.string() + ".impl";
    fs::remove(transcript, ec);
    static_cast<void>(run({driver.string(), "--replay-trace", minimal.string(), "--impl-transcript", transcript.string()}));
    std::printf("styx: minimal counterexample (spec vs implementation)\n");
    std::fflush(stdout);
    static_cast<void>(run({STYX_LAKE, "exe", "styx-codegen", "--explain", o.spec, minimal.string(), transcript.string()},
                          STYX_SOURCE_DIR));
    std::printf("styx: replay with %s --replay-trace %s\n", driver.c_str(), minimal.c_str());
  }
  return rc;
}

int usage() {
  std::fprintf(stderr,
               "usage: styx check <Spec.decl> --impl <header> --type <C++ type> [--backend prng|libfuzzer]\n"
               "                  [--runs N] [--seed N] [--max-ops N] [--work DIR] [-D NAME[=VALUE]]... [-I DIR]...\n");
  return kUsage;
}

}

int main(int argc, char** argv) try {
  const std::vector<std::string_view> args(argv + 1, argv + argc);
  if (args.size() < 2 || args[0] != "check") return usage();
  Options o;
  o.spec = std::string(args[1]);
  for (std::size_t i = 2; i < args.size(); ++i) {
    const std::string_view a = args[i];
    if (i + 1 >= args.size()) return usage();
    const std::string v(args[++i]);
    if (a == "--impl") {
      o.impl = v;
    } else if (a == "--type") {
      o.type = v;
    } else if (a == "--backend" && (v == "prng" || v == "libfuzzer")) {
      o.backend = v;
    } else if (a == "--runs") {
      o.runs = v;
    } else if (a == "--seed") {
      o.seed = v;
    } else if (a == "--max-ops") {
      o.max_ops = v;
    } else if (a == "--work") {
      o.work = v;
    } else if (a == "-D") {
      o.defines.push_back(v);
    } else if (a == "-I") {
      o.includes.push_back(v);
    } else {
      return usage();
    }
  }
  if (o.impl.empty() || o.type.empty()) return usage();
  for (const std::string& n : {o.runs, o.seed, o.max_ops}) {
    if (n.empty() || n.find_first_not_of("0123456789") != std::string::npos) return usage();
  }
  return check(o);
} catch (const std::exception& e) {
  std::fprintf(stderr, "styx: %s\n", e.what());
  return kGateFailed;
}
