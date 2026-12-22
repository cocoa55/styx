#include <fcntl.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <numeric>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

extern "C" char** environ;

namespace {

namespace fs = std::filesystem;

constexpr int kGateFailed = 3;
constexpr int kUsage = 64;

std::optional<std::uint64_t> parse_u64(const std::string& s) {
  if (s.empty()) return std::nullopt;
  std::uint64_t v = 0;
  const auto* end = s.data() + s.size();
  const auto [ptr, ec] = std::from_chars(s.data(), end, v);
  if (ec != std::errc{} || ptr != end) return std::nullopt;
  return v;
}

struct Options {
  std::string spec;
  std::string impl;
  std::string type;
  std::string backend = "hybrid";
  std::string runs = "10000";
  std::string fuzz_runs = "50000";
  std::string seed = "0";
  std::string max_ops = "64";
  bool runs_set = false;
  bool max_ops_set = false;
  std::size_t threads = 1;
  std::string linearize_steps = "200000";
  std::string deadlock_timeout = "500";
  bool deadlock_timeout_set = false;
  std::string sched = "portfolio";
  bool sched_set = false;
  std::string pct_depth = "3";
  bool pct_depth_set = false;
  bool forbid_allocs = false;
  bool spec_breaks = false;
  std::size_t keep_going = 1;
  std::optional<std::string> work;
  std::optional<std::string> spec_root;
  std::vector<std::string> defines;
  std::vector<std::string> includes;
  std::vector<std::string> links;
  std::vector<std::string> sources;
  std::vector<std::string> sources_b;
  std::string stdlib = "libc++";
  bool adapter = false;
  std::string impl_b;
  std::string type_b;
  std::vector<std::string> includes_b;
  std::vector<std::string> links_b;
  std::vector<std::string> known;
  std::vector<std::string> known_classes;
};

pid_t spawn(const std::vector<std::string>& argv, const std::optional<std::string>& cwd = std::nullopt,
            const std::vector<std::string>& extra_env = {}, const std::optional<std::string>& stderr_path = std::nullopt) {
  std::vector<std::string> owned = argv;
  std::vector<char*> args;
  args.reserve(owned.size() + 1);
  for (auto& a : owned) args.push_back(a.data());
  args.push_back(nullptr);
  std::vector<std::string> env_owned = extra_env;
  std::vector<std::string_view> override_keys;
  override_keys.reserve(env_owned.size());
  for (const auto& e : env_owned) {
    const auto eq = e.find('=');
    override_keys.emplace_back(e.data(), eq == std::string::npos ? e.size() : eq);
  }
  std::vector<char*> env;
  std::size_t env_count = 0;
  for (char** e = environ; *e != nullptr; ++e) ++env_count;
  env.reserve(env_owned.size() + env_count + 1);
  for (auto& e : env_owned) env.push_back(e.data());
  for (char** e = environ; *e != nullptr; ++e) {
    const std::string_view entry(*e);
    const auto eq = entry.find('=');
    const std::string_view key = entry.substr(0, eq == std::string_view::npos ? entry.size() : eq);
    if (std::find(override_keys.begin(), override_keys.end(), key) == override_keys.end()) env.push_back(*e);
  }
  env.push_back(nullptr);
  posix_spawn_file_actions_t actions{};
  posix_spawn_file_actions_init(&actions);
  if (cwd) {
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#endif
    posix_spawn_file_actions_addchdir_np(&actions, cwd->c_str());
#if defined(__clang__)
#pragma clang diagnostic pop
#endif
  }
  if (stderr_path) {
    posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, stderr_path->c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
  }
  pid_t pid = 0;
  const int rc = posix_spawnp(&pid, args[0], &actions, nullptr, args.data(), env.data());
  posix_spawn_file_actions_destroy(&actions);
  if (rc != 0) {
    std::fprintf(stderr, "styx: cannot run %s\n", argv[0].c_str());
    return -1;
  }
  return pid;
}

int wait_for(pid_t pid) {
  if (pid < 0) return 127;
  int status = 0;
  pid_t got = -1;
  do {
    got = waitpid(pid, &status, 0);
  } while (got < 0 && errno == EINTR);
  if (got != pid) return 127;
  if (WIFEXITED(status)) return WEXITSTATUS(status);
  return 128 + WTERMSIG(status);
}

int run(const std::vector<std::string>& argv, const std::optional<std::string>& cwd = std::nullopt,
        const std::vector<std::string>& extra_env = {}, const std::optional<std::string>& stderr_path = std::nullopt) {
  return wait_for(spawn(argv, cwd, extra_env, stderr_path));
}

class BackgroundJob {
 public:
  BackgroundJob() = default;
  BackgroundJob(const BackgroundJob&) = delete;
  BackgroundJob& operator=(const BackgroundJob&) = delete;
  BackgroundJob(BackgroundJob&&) = delete;
  BackgroundJob& operator=(BackgroundJob&&) = delete;
  ~BackgroundJob() { static_cast<void>(wait()); }

  void start(const std::vector<std::string>& argv, const std::string& stderr_path) {
    static_cast<void>(wait());
    pid_ = spawn(argv, std::nullopt, {}, stderr_path);
  }
  [[nodiscard]] bool started() const { return pid_ >= 0; }
  int wait() {
    if (pid_ < 0) return 127;
    const int rc = wait_for(pid_);
    pid_ = -1;
    return rc;
  }
 private:
  pid_t pid_ = -1;
};

std::string read_text(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

std::optional<std::string> frame_name(std::string_view line) {
  if (line.size() < 3 || line[0] != '#' || std::isdigit(static_cast<unsigned char>(line[1])) == 0) return std::nullopt;
  const auto space = line.find(' ');
  if (space == std::string_view::npos) return std::nullopt;
  return std::string(line.substr(space + 1));
}

void print_codegen_log(const fs::path& log) {
  std::ifstream in(log);
  constexpr std::size_t kMaxFrameGroups = 12;
  std::string line;
  std::string run_name;
  std::size_t run_first = 0;
  std::size_t run_count = 0;
  std::size_t frames = 0;
  std::size_t groups = 0;
  std::string innermost;
  bool deep = false;
  const auto flush = [&] {
    if (run_count == 0) return;
    if (groups < kMaxFrameGroups) {
      if (run_count == 1) {
        std::fprintf(stderr, "#%zu %s\n", run_first, run_name.c_str());
      } else {
        std::fprintf(stderr, "#%zu-#%zu %s (%zu frames)\n", run_first, run_first + run_count - 1, run_name.c_str(),
                     run_count);
      }
    }
    ++groups;
    run_count = 0;
  };
  while (std::getline(in, line)) {
    if (line.find("deep recursion was detected") != std::string::npos ||
        line.find("Stack overflow detected") != std::string::npos) {
      deep = true;
    }
    if (const auto name = frame_name(line)) {
      ++frames;
      if (innermost.empty()) innermost = *name;
      if (run_count != 0 && *name == run_name) {
        ++run_count;
        continue;
      }
      flush();
      run_name = *name;
      run_first = frames;
      run_count = 1;
      continue;
    }
    flush();
    std::fprintf(stderr, "%s\n", line.c_str());
  }
  flush();
  if (groups > kMaxFrameGroups) {
    std::fprintf(stderr, "... %zu more frame groups (full log: %s)\n", groups - kMaxFrameGroups, log.c_str());
  }
  if (deep) {
    std::fprintf(stderr,
                 "styx: the spec recursed too deeply while styx-codegen evaluated it on sample inputs%s%s%s. "
                 "Make that function tail-recursive or structurally smaller, or narrow its input with cpp_range.\n",
                 innermost.empty() ? "" : " (innermost function: ", innermost.c_str(), innermost.empty() ? "" : ")");
  }
}

int run_codegen(const std::vector<std::string>& argv, const std::string& cwd, const fs::path& gen) {
  std::error_code ec;
  fs::create_directories(gen, ec);
  const fs::path log = gen / "codegen.log";
  const int rc = run(argv, cwd, {}, log.string());
  print_codegen_log(log);
  return rc;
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

void write_text_if_changed(const fs::path& path, const std::string& text) {
  if (fs::exists(path)) {
    std::ifstream in(path, std::ios::binary);
    const std::string existing((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (in.good() || in.eof()) {
      if (existing == text) return;
    }
  }
  std::ofstream out(path, std::ios::trunc | std::ios::binary);
  out.write(text.data(), static_cast<std::streamsize>(text.size()));
  out.flush();
  if (!out.good()) throw std::runtime_error("failed to write " + path.string());
}

bool changed_after(const std::string& file, const timespec& moment) {
  struct stat info{};
  if (stat(file.c_str(), &info) != 0) return true;
#if defined(__APPLE__)
  const timespec changed = info.st_ctimespec;
#else
  const timespec changed = info.st_ctim;
#endif
  return changed.tv_sec > moment.tv_sec || (changed.tv_sec == moment.tv_sec && changed.tv_nsec > moment.tv_nsec);
}

std::vector<std::string> parse_depfile(const std::string& text) {
  std::vector<std::string> files;
  std::string word;
  for (std::size_t i = std::min(text.find(':'), text.size() - 1) + 1; i < text.size(); ++i) {
    const char c = text[i];
    const char next = i + 1 < text.size() ? text[i + 1] : '\n';
    if ((c == '\\' && next != '\n') || (c == '$' && next == '$')) {
      word.push_back(next);
      ++i;
    } else if (c == ' ' || c == '\n' || c == '\\') {
      if (!word.empty()) files.push_back(std::exchange(word, {}));
    } else {
      word.push_back(c);
    }
  }
  return files;
}

bool has_own_content(const std::string& library) {
  std::array<char, 8> head{};
  std::ifstream(library, std::ios::binary).read(head.data(), head.size());
  const std::string_view magic(head.data(), head.size());
  return magic == "!<arch>\n" || magic.starts_with("\x7f" "ELF") || magic.starts_with("\xcf\xfa\xed\xfe");
}

class CachedStep {
 public:
  CachedStep(const fs::path& work, const std::string& name, const std::vector<std::string>& compile,
             const std::vector<std::string>& command, std::vector<std::string> inputs, std::vector<std::string> outputs = {})
      : files_(std::move(inputs)), outputs_(std::move(outputs)), stored_(work / "cache" / (name + ".key")) {
    std::error_code ec;
    fs::create_directories(stored_.parent_path(), ec);
    files_.push_back((work / "cache" / (name + ".compiler")).string());
    if (run({compile[0], "-v"}, std::nullopt, {}, files_.back()) != 0) return;
    clock_gettime(CLOCK_REALTIME, &started_);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    const std::string deps = (work / "cache" / (name + ".d")).string();
    fs::remove(deps, ec);
    auto scan = compile;
    scan.insert(scan.end(), {"-w", "-M", "-MF", deps});
    if (run(scan, std::nullopt, {}, "/dev/null") != 0) return;
    const auto found = parse_depfile(read_text(deps));
    if (found.empty()) return;
    files_.insert(files_.end(), found.begin(), found.end());
    std::uint64_t hash = 14695981039346656037U;
    for (const auto& part : command) add(hash, part);
    for (const auto& file : files_) {
      if (!fs::is_regular_file(file, ec)) return;
      const std::string text = read_text(file);
      if (text.contains(".incbin") && !file.starts_with("/usr/")) return;
      add(hash, file);
      add(hash, text);
    }
    key_ = std::to_string(hash);
  }

  [[nodiscard]] bool fresh() const {
    const auto outputs = output_hash();
    return !key_.empty() && outputs && read_text(stored_) == key_ + *outputs;
  }

  int finish(int rc) const {
    std::error_code ec;
    fs::remove(stored_, ec);
    const auto outputs = output_hash();
    if (rc != 0 || key_.empty() || !outputs) return rc;
    if (std::ranges::any_of(files_, [&](const std::string& file) { return changed_after(file, started_); })) return rc;
    std::ofstream(stored_, std::ios::binary) << key_ + *outputs;
    return rc;
  }

 private:
  static void add(std::uint64_t& hash, const std::string& text) {
    for (const char c : text) hash = (hash ^ static_cast<unsigned char>(c)) * 1099511628211U;
    hash = (hash ^ text.size()) * 1099511628211U;
  }

  [[nodiscard]] std::optional<std::string> output_hash() const {
    std::uint64_t hash = 14695981039346656037U;
    for (const auto& file : outputs_) {
      std::error_code ec;
      if (!fs::is_regular_file(file, ec)) return std::nullopt;
      add(hash, read_text(file));
    }
    return " " + std::to_string(hash);
  }

  std::vector<std::string> files_;
  std::vector<std::string> outputs_;
  fs::path stored_;
  std::string key_;
  timespec started_{};
};

bool gate(int n, const char* what, int rc, const char* note = "") {
  std::printf("styx gate %d/4 %s: %s%s\n", n, what, rc == 0 ? "ok" : "FAILED", note);
  std::fflush(stdout);
  return rc == 0;
}

std::string spec_module(const std::string& spec) {
  const auto last = spec.rfind('.');
  return last == std::string::npos ? std::string() : spec.substr(0, last);
}

bool valid_spec_name(std::string_view spec) {
  std::size_t parts = 0;
  std::size_t start = 0;
  while (start <= spec.size()) {
    const std::size_t end = std::min(spec.find('.', start), spec.size());
    const std::string_view part = spec.substr(start, end - start);
    const auto c0 = part.empty() ? 0 : static_cast<unsigned char>(part.front());
    if (part.empty() || (std::isalpha(c0) == 0 && c0 != '_')) return false;
    for (const char ch : part) {
      const auto c = static_cast<unsigned char>(ch);
      if (std::isalnum(c) == 0 && c != '_' && c != '\'') return false;
    }
    ++parts;
    start = end + 1;
  }
  return parts >= 2;
}

fs::file_time_type newest(const std::vector<std::string>& paths) {
  fs::file_time_type out = fs::file_time_type::min();
  for (const auto& p : paths) {
    std::error_code ec;
    const auto t = fs::last_write_time(p, ec);
    if (ec) return fs::file_time_type::max();
    out = std::max(out, t);
  }
  return out;
}

std::string toml_string(const std::string& text) {
  std::string out = "\"";
  for (const char c : text) {
    if (c == '"' || c == '\\') out.push_back('\\');
    out.push_back(c);
  }
  return out + "\"";
}

int build_external(const Options& o, const fs::path& spec_root, const std::string& snake, const fs::path& lake_dir,
                   const fs::path& gen, const fs::path& oracle) {
  const std::string mod = spec_module(o.spec);
  fs::create_directories(lake_dir);
  {
    std::ifstream src(fs::path(STYX_SOURCE_DIR) / "lean-toolchain", std::ios::binary);
    const std::string tc((std::istreambuf_iterator<char>(src)), std::istreambuf_iterator<char>());
    write_text_if_changed(lake_dir / "lean-toolchain", tc);
  }
  std::vector<std::string> roots{mod};
  std::error_code dec;
  for (const auto& entry : fs::directory_iterator(spec_root, dec)) {
    if (!entry.is_regular_file() || entry.path().extension() != ".lean") continue;
    const std::string stem = entry.path().stem().string();
    if (valid_spec_name(stem + ".x") && std::find(roots.begin(), roots.end(), stem) == roots.end()) {
      roots.push_back(stem);
    }
  }
  std::sort(roots.begin(), roots.end());
  std::string roots_toml;
  for (std::size_t i = 0; i < roots.size(); ++i) {
    if (i > 0) roots_toml += ", ";
    roots_toml += toml_string(roots[i]);
  }
  write_text_if_changed(lake_dir / "lakefile.toml",
                        "name = \"styxext\"\n\n[[require]]\nname = \"styx\"\npath = " + toml_string(STYX_SOURCE_DIR) +
                            "\n\n[[lean_lib]]\nname = \"StyxSpecs\"\nsrcDir = " +
                            toml_string(fs::absolute(spec_root).string()) + "\nroots = [" + roots_toml +
                            "]\n\n[[lean_lib]]\nname = \"StyxExt\"\n");
  write_text_if_changed(
      lake_dir / "StyxExt.lean",
      "module\n\npublic import Styx.Oracle\npublic import " + mod +
          "\nmeta import Styx.OracleCmd\n\n@[expose] public section\n\nnamespace StyxExt\n\nstyx_oracle " + snake +
          " := _root_." + o.spec + "\n\nend StyxExt\n");
  int rc = run({STYX_LAKE, "build", "StyxExt"}, lake_dir.string());
  if (rc != 0) return rc;
  std::vector<std::string> ir_files;
  for (const auto& entry : fs::recursive_directory_iterator(lake_dir / ".lake" / "build" / "ir")) {
    if (entry.path().extension() == ".c") ir_files.push_back(entry.path().string());
  }
  const fs::path gen_contract = gen / (snake + "_contract.hpp");
  const fs::path gen_harness = gen / (snake + "_harness.hpp");
  std::error_code ec;
  std::vector<std::string> gen_inputs = ir_files;
  gen_inputs.push_back((fs::path(STYX_SOURCE_DIR) / ".lake" / "build" / "bin" / "styx-codegen").string());
  const auto ir_newest = newest(gen_inputs);
  const auto contract_time = fs::last_write_time(gen_contract, ec);
  const bool contract_fresh = !ec && contract_time > ir_newest;
  const auto harness_time = fs::last_write_time(gen_harness, ec);
  const bool harness_fresh = !ec && harness_time > ir_newest;
  if (!contract_fresh || !harness_fresh) {
    rc = run_codegen({STYX_LAKE, "exe", "styx-codegen", o.spec, gen.string()}, lake_dir.string(), gen);
    if (rc != 0) return rc;
  } else {
    print_codegen_log(gen / "codegen.log");
  }
  std::vector<std::string> inputs{std::string(STYX_SOURCE_DIR) + "/ffi/styx_ffi_bridge.c",
                                  std::string(STYX_SOURCE_DIR) + "/ffi/styx_oracle.c",
                                  std::string(STYX_SOURCE_DIR) + "/ffi/styx_oracle.map", STYX_IR_LIB};
  for (const auto& c : ir_files) inputs.push_back(c);
  const auto built = fs::last_write_time(oracle, ec);
  if (!ec && built > newest(inputs)) return 0;
  std::vector<std::string> cc{STYX_CC, "-shared", "-fPIC", "-O2", "-w", "-pthread", "-fstack-protector-strong",
                              "-ffunction-sections", "-fdata-sections",
                              std::string("-I") + STYX_LEAN_INCLUDE, std::string("-I") + STYX_SOURCE_DIR + "/ffi",
                              "-DSTYX_ORACLE=" + snake, "-DSTYX_EXTRA_INIT=runtime_initialize_styxext_StyxExt"};
#if !defined(__APPLE__)
  cc.emplace_back("-fstack-clash-protection");
#endif
  for (const auto& c : inputs) {
    if (c.ends_with(".c")) cc.push_back(c);
  }
  cc.emplace_back(STYX_IR_LIB);
#if defined(__APPLE__)
  cc.insert(cc.end(), {"-o", oracle.string(), "-L" + std::string(STYX_LEAN_LIBDIR), "-lleanshared",
                       "-Wl,-rpath," + std::string(STYX_LEAN_LIBDIR),
                       "-Wl,-install_name,@rpath/" + oracle.filename().string(),
                       "-Wl,-dead_strip", "-Wl,-undefined,dynamic_lookup"});
#else
  cc.insert(cc.end(), {"-o", oracle.string(), "-L" + std::string(STYX_LEAN_LIBDIR), "-lleanshared",
                       std::string("-Wl,-rpath,") + STYX_LEAN_LIBDIR, "-Wl,-z,relro,-z,now,-z,noexecstack",
                       "-Wl,--as-needed", "-Wl,--gc-sections",
                       std::string("-Wl,--version-script=") + STYX_SOURCE_DIR + "/ffi/styx_oracle.map"});
#endif
  return run(cc);
}

std::vector<std::string> common_flags(const Options& o, const fs::path& gen, const fs::path& impl_dir,
                                      const std::vector<std::string>& includes) {
  std::vector<std::string> flags{"-std=c++23", "-stdlib=" + o.stdlib, "-Wall", "-Wextra", "-Werror",
                                 "-I" + gen.string(), "-I" + impl_dir.string(),
                                 std::string("-I") + STYX_SOURCE_DIR + "/cpp",
                                 std::string("-I") + STYX_SOURCE_DIR + "/ffi"};
  for (const auto& d : o.defines) flags.push_back("-D" + d);
  for (const auto& dir : includes) {
    flags.emplace_back("-isystem");
    flags.push_back(fs::absolute(dir).string());
  }
  return flags;
}

std::optional<std::vector<std::string>> compile_sources(const Options& o, const std::vector<std::string>& sources,
                                                        const std::vector<std::string>& includes,
                                                        const std::vector<std::string>& sanitizers, const fs::path& out) {
  std::vector<std::string> objects;
  fs::create_directories(out);
  for (const auto& source : sources) {
    const bool is_c = source.ends_with(".c");
    const fs::path object = out / (std::to_string(objects.size()) + ".o");
    std::vector<std::string> cc{is_c ? STYX_CC : STYX_CXX, "-c", fs::absolute(source).string(), "-o", object.string(), "-w"};
    if (!is_c) cc.insert(cc.end(), {"-std=c++23", "-stdlib=" + o.stdlib});
    for (const auto& d : o.defines) cc.push_back("-D" + d);
    for (const auto& dir : includes) cc.push_back("-I" + fs::absolute(dir).string());
    cc.insert(cc.end(), sanitizers.begin(), sanitizers.end());
    const CachedStep step(out, std::to_string(objects.size()), cc, cc, {fs::canonical(cc[0]).string()}, {object.string()});
    if (!step.fresh() && step.finish(run(cc)) != 0) {
      std::fprintf(stderr, "styx: cannot compile source %s\n", source.c_str());
      return std::nullopt;
    }
    objects.push_back(object.string());
  }
  return objects;
}

std::optional<fs::path> first_crash(const fs::path& dir) {
  std::error_code ec;
  for (const auto& entry : fs::directory_iterator(dir, ec)) {
    const std::string name = entry.path().filename().string();
    if (name.starts_with("crash-") || name.starts_with("timeout-") || name.starts_with("oom-")) return entry.path();
  }
  return std::nullopt;
}

struct Recorded {
  int verdict = 0;
  std::vector<std::pair<std::uint64_t, std::uint64_t>> steps;
};

std::vector<Recorded> parse_steps(const std::string& bytes) {
  std::vector<Recorded> out;
  const auto at = [&](std::size_t pos, std::size_t width) {
    std::uint64_t v = 0;
    for (std::size_t b = width; b-- > 0;) v = (v << 8U) | static_cast<std::uint8_t>(bytes[pos + b]);
    return v;
  };
  std::size_t pos = 0;
  while (pos + 5 <= bytes.size()) {
    Recorded r;
    r.verdict = static_cast<std::uint8_t>(bytes[pos]);
    const std::uint64_t n = at(pos + 1, 4);
    pos += 5;
    if (pos + n * 16 > bytes.size()) break;
    for (std::uint64_t k = 0; k < n; ++k, pos += 16) r.steps.emplace_back(at(pos, 8), at(pos + 8, 8));
    out.push_back(std::move(r));
  }
  return out;
}

std::optional<std::string> first_difference(const std::vector<std::pair<std::uint64_t, std::uint64_t>>& a,
                                            const std::vector<std::pair<std::uint64_t, std::uint64_t>>& b) {
  const std::size_t n = std::max(a.size(), b.size());
  for (std::size_t i = 0; i < n; ++i) {
    if (i < a.size() && i < b.size() && a[i].first == b[i].first) continue;
    return (i < a.size() ? std::to_string(a[i].second) : "end") + "/" + (i < b.size() ? std::to_string(b[i].second) : "end");
  }
  return std::nullopt;
}

std::vector<std::string> known_env(const std::vector<std::string>& known, const std::string& extra) {
  std::string joined = extra;
  for (const auto& d : known) joined += (joined.empty() ? "" : ":") + d;
  if (joined.empty()) return {};
  return {"STYX_KNOWN=" + joined};
}

std::vector<std::string> triage_env(const Options& o) {
  auto env = known_env(o.known, {});
  if (o.known_classes.empty()) return env;
  std::string joined = "STYX_KNOWN_CLASSES=";
  for (const auto& cls : o.known_classes) joined += cls + "\n";
  env.push_back(joined);
  return env;
}

std::string driver_source(const std::string& impl, const std::string& snake, const std::string& type,
                           const std::string& max_ops) {
  return "#include \"" + impl + "\"\n#include \"" + snake + "_harness.hpp\"\n#include \"styx_check.hpp\"\n\n" +
         "using StyxHarness = styx::" + snake + "::Harness;\nusing StyxImpl = " + type + ";\n\n" +
         "std::vector<std::uint8_t> styx::" + snake + "::spec_input(const spec::Op& op) {\n" +
         "  return styx::check::spec_input(styx::encode_bytes(op));\n}\n\n" +
         "#if defined(STYX_LIBFUZZER)\n" +
         "extern \"C\" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {\n" +
         "  return styx::check::fuzz_one<StyxHarness, StyxImpl>(data, size, " + max_ops + ");\n}\n" +
         "#else\nint main(int argc, char** argv) { return styx::check::main<StyxHarness, StyxImpl>(argc, argv); }\n#endif\n\n" +
         "extern \"C\" const char* __asan_default_options() { return \"detect_leaks=0:alloc_dealloc_mismatch=0:abort_on_error=0:exitcode=77\"; }\n" +
         "extern \"C\" const char* __ubsan_default_options() { return \"halt_on_error=1:abort_on_error=0:exitcode=78:print_stacktrace=1\"; }\n";
}

std::string tsan_driver_source(const std::string& impl, const std::string& snake, const std::string& type) {
  return "#include \"" + impl + "\"\n#include \"" + snake + "_harness.hpp\"\n#include \"styx_check.hpp\"\n\n" +
         "using StyxHarness = styx::" + snake + "::Harness;\nusing StyxImpl = " + type + ";\n\n" +
         "std::vector<std::uint8_t> styx::" + snake + "::spec_input(const spec::Op& op) {\n" +
         "  return styx::check::spec_input(styx::encode_bytes(op));\n}\n\n" +
         "int main(int argc, char** argv) { return styx::check::main<StyxHarness, StyxImpl>(argc, argv); }\n\n" +
         "extern \"C\" const char* __tsan_default_options() {\n" +
         "  return \"halt_on_error=1:abort_on_error=0:exitcode=76:second_deadlock_stack=1\";\n}\n";
}

int run_concurrent(const Options& o, const fs::path& impl, const std::string& snake,
                   const std::vector<std::string>& flags, const fs::path& oracle_dir, const fs::path& lake_dir,
                   const fs::path& work) {
  const std::string conc_runs = o.runs_set ? o.runs : "2000";
  const std::string conc_max_ops = o.max_ops_set ? o.max_ops : "24";
  const std::string threads_str = std::to_string(o.threads);

  std::vector<std::string> base_san{"-O1", "-g", "-fno-omit-frame-pointer", "-fno-sanitize-recover=all", "-pthread",
                                    "-DSTYX_SANITIZED",
                                    "-D_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_EXTENSIVE", "-D_GLIBCXX_ASSERTIONS"};
  std::vector<std::string> link{
      "-L" + oracle_dir.string(), "-lstyx_oracle_" + snake,
#if defined(__APPLE__)
      "-Wl,-rpath," + oracle_dir.string(), "-Wl,-rpath," + std::string(STYX_LEAN_LIBDIR)
#else
      "-Wl,-rpath," + oracle_dir.string() + ":" + STYX_LEAN_LIBDIR
#endif
  };
  for (const auto& l : o.links) link.push_back(fs::exists(l) ? fs::absolute(l).string() : l);

  const auto add_sources = [&](std::vector<std::string>& build, const std::string& sanitize, const char* sub) {
    std::vector<std::string> san = base_san;
    san.push_back(sanitize);
    const auto objects = compile_sources(o, o.sources, o.includes, san, work / sub);
    if (!objects) return gate(4, "concurrent check", 1);
    build.insert(build.begin() + 2, objects->begin(), objects->end());
    return true;
  };

  const fs::path tsan_tu = work / "driver_tsan.cpp";
  write_text_if_changed(tsan_tu, tsan_driver_source(impl.string(), snake, o.type));
  const fs::path driver_tsan = work / "driver_tsan";
  std::vector<std::string> build_tsan{STYX_CXX, tsan_tu.string(), "-o", driver_tsan.string(), "-fsanitize=thread"};
  build_tsan.insert(build_tsan.end(), flags.begin(), flags.end());
  build_tsan.insert(build_tsan.end(), base_san.begin(), base_san.end());
  build_tsan.insert(build_tsan.end(), link.begin(), link.end());
  if (!add_sources(build_tsan, "-fsanitize=thread", "src_tsan")) return kGateFailed;
  if (run(build_tsan) != 0) {
    gate(4, "concurrent check", 1);
    return kGateFailed;
  }

  const fs::path asan_tu = work / "driver.cpp";
  write_text_if_changed(asan_tu, driver_source(impl.string(), snake, o.type, conc_max_ops));
  const fs::path driver_asan = work / "driver";
  std::vector<std::string> build_asan{STYX_CXX, asan_tu.string(), "-o", driver_asan.string(),
                                      "-fsanitize=address,undefined"};
  build_asan.insert(build_asan.end(), flags.begin(), flags.end());
  build_asan.insert(build_asan.end(), base_san.begin(), base_san.end());
  if (o.forbid_allocs) build_asan.emplace_back("-DSTYX_FORBID_ALLOCS");
  build_asan.insert(build_asan.end(), link.begin(), link.end());
  if (!add_sources(build_asan, "-fsanitize=address,undefined", "src")) return kGateFailed;
  if (run(build_asan) != 0) {
    gate(4, "concurrent check", 1);
    return kGateFailed;
  }

  const fs::path work_art = work / "failure.work";
  const fs::path hist_art = work / "failure.hist";
  const fs::path min_work = work_art.string() + ".min";
  const fs::path min_hist = hist_art.string() + ".min";
  std::error_code ec;

  const auto run_pass = [&](const fs::path& bin, const char* label,
                            const std::vector<std::string>& pass_env) -> int {
    fs::remove(work_art, ec);
    fs::remove(hist_art, ec);
    fs::remove(min_work, ec);
    fs::remove(min_hist, ec);
    int rc = run({bin.string(), "--threads", threads_str, "--seed", o.seed, "--runs", conc_runs, "--max-ops",
                  conc_max_ops, "--linearize-steps", o.linearize_steps, "--deadlock-timeout", o.deadlock_timeout,
                  "--sched", o.sched, "--pct-depth", o.pct_depth, "--artifact", work_art.string(), "--history-out",
                  hist_art.string()},
                 std::nullopt, pass_env);
    if (rc == 0) return 0;
    if ((rc == 6 || rc == 76 || rc == 77 || rc == 78 || rc == 79 || rc == 80 || rc >= 128) && fs::exists(work_art)) {
      static_cast<void>(run({bin.string(), "--shrink-workload", work_art.string(), "--threads", threads_str,
                             "--linearize-steps", o.linearize_steps, "--deadlock-timeout", o.deadlock_timeout,
                             "--sched", o.sched, "--pct-depth", o.pct_depth, "--history-out", min_hist.string()},
                            std::nullopt, pass_env));
    }
    gate(4, "concurrent check", rc);
    std::printf("styx: concurrent pass (%s) failed with exit %d\n", label, rc);
    const auto explain = [&](const fs::path& hist) {
      std::fflush(stdout);
      static_cast<void>(run({STYX_LAKE, "exe", "styx-codegen", "--explain-history", o.spec, hist.string(),
                             o.linearize_steps},
                            lake_dir.string()));
      std::printf("styx: replay history with %s --replay-history %s --linearize-steps %s\n", bin.c_str(),
                  hist.c_str(), o.linearize_steps.c_str());
    };
    if (rc == 80 && (fs::exists(min_work) || fs::exists(work_art))) {
      std::printf("styx: the Lean oracle crashed on this workload; the implementation was not at fault\n");
    } else if (rc == 6) {
      std::printf("styx: concurrent pass detected a deadlock or hang (exit 6); raise --deadlock-timeout if "
                  "legitimate bursts take longer\n");
    } else if (rc == 1 && fs::exists(min_hist)) {
      std::printf("styx: minimal concurrent counterexample (timeline & linearizability diagnosis)\n");
      explain(min_hist);
    } else if (rc == 7) {
      std::printf("styx: concurrent pass exhausted the linearizability step budget (exit 7)\n");
      if (fs::exists(hist_art)) {
        std::printf("styx: concurrent history hitting linearizability step limit (timeline & diagnosis)\n");
        explain(hist_art);
      }
    } else if (rc == 2) {
      std::printf("styx: concurrent pass encountered an oracle or history error (exit 2)\n");
      if (fs::exists(hist_art)) explain(hist_art);
    }
    const fs::path& replay_work = fs::exists(min_work) ? min_work : work_art;
    if (fs::exists(replay_work)) {
      std::printf("styx: replay workload with %s --replay-workload %s --threads %s --retries 8 --linearize-steps %s "
                  "--deadlock-timeout %s\n",
                  bin.c_str(), replay_work.c_str(), threads_str.c_str(), o.linearize_steps.c_str(),
                  o.deadlock_timeout.c_str());
    }
    std::fflush(stdout);
    return rc;
  };

  const std::vector<std::string> tsan_env{
      "TSAN_OPTIONS=halt_on_error=1:abort_on_error=0:exitcode=76:second_deadlock_stack=1",
      "UBSAN_OPTIONS=",
      "ASAN_OPTIONS=",
  };
  const std::vector<std::string> asan_env{"TSAN_OPTIONS="};
  if (const int rc = run_pass(driver_tsan, "tsan", tsan_env); rc != 0) return rc;
  if (const int rc = run_pass(driver_asan, "asan+ubsan", asan_env); rc != 0) return rc;
  gate(4, "concurrent check", 0);
  return 0;
}

int run_diff(const Options& o, const fs::path& gen, const std::string& snake, const fs::path& oracle_dir,
             const fs::path& lake_dir, const fs::path& work) {
  const fs::path impl_a = fs::absolute(o.impl);
  const fs::path impl_b = fs::absolute(o.impl_b);
  if (!fs::exists(impl_b)) {
    std::fprintf(stderr, "styx: implementation header %s not found\n", impl_b.c_str());
    return kUsage;
  }
  const std::string type_b = o.type_b.empty() ? o.type : o.type_b;
  const std::string cxx = fs::exists(STYX_CXX) ? fs::canonical(STYX_CXX).string() : std::string(STYX_CXX);
  const std::string name_a = "A (" + impl_a.filename().string() + ")";
  const std::string name_b = "B (" + impl_b.filename().string() + ")";

  const auto build_one = [&](const fs::path& impl, const std::string& type, const std::vector<std::string>& includes,
                             const std::vector<std::string>& links, const std::vector<std::string>& sources,
                             const std::string& suffix) -> std::optional<fs::path> {
    const auto flags = common_flags(o, gen, impl.parent_path(), includes);
    const fs::path contract_tu = work / ("contract_" + suffix + ".cpp");
    write_text_if_changed(contract_tu, "#include \"" + impl.string() + "\"\n#include \"" + snake +
                                           "_contract.hpp\"\n\nstatic_assert(styx::" + snake + "::Implementation<" +
                                           type + ">);\n");
    std::vector<std::string> compile{STYX_CXX, "-fsyntax-only", contract_tu.string()};
    compile.insert(compile.end(), flags.begin(), flags.end());
    const CachedStep contract(work, "contract_" + suffix, compile, compile, {cxx});
    if (!contract.fresh() && contract.finish(run(compile)) != 0) {
      std::fprintf(stderr, "styx: implementation %s does not satisfy the contract\n", impl.filename().c_str());
      return std::nullopt;
    }
    const fs::path driver_tu = work / ("driver_" + suffix + ".cpp");
    write_text_if_changed(driver_tu, driver_source(impl.string(), snake, type, o.max_ops));
    std::vector<std::string> san{"-O1", "-g", "-fno-omit-frame-pointer", "-fno-sanitize-recover=all", "-DSTYX_SANITIZED",
                                 "-D_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_EXTENSIVE", "-D_GLIBCXX_ASSERTIONS"};
    if (o.forbid_allocs) san.emplace_back("-DSTYX_FORBID_ALLOCS");
    std::vector<std::string> link{
        "-L" + oracle_dir.string(), "-lstyx_oracle_" + snake,
#if defined(__APPLE__)
        "-Wl,-rpath," + oracle_dir.string(), "-Wl,-rpath," + std::string(STYX_LEAN_LIBDIR)
#else
        "-Wl,-rpath," + oracle_dir.string() + ":" + STYX_LEAN_LIBDIR
#endif
    };
    for (const auto& l : links) link.push_back(fs::exists(l) ? fs::absolute(l).string() : l);
    fs::path driver = work / ("driver_" + suffix);
    san.emplace_back("-fsanitize=address,undefined");
    const fs::path object = work / ("driver_" + suffix + ".o");
    std::vector<std::string> cc{STYX_CXX, "-c", driver_tu.string(), "-o", object.string(), "-DSTYX_COMPARE_IMPLS"};
    cc.insert(cc.end(), flags.begin(), flags.end());
    cc.insert(cc.end(), san.begin(), san.end());
    const CachedStep step(work, "driver_" + suffix, cc, cc, {cxx}, {object.string()});
    if (!step.fresh() && step.finish(run(cc)) != 0) return std::nullopt;
    std::vector<std::string> build{STYX_CXX, object.string(), "-o", driver.string(), "-Qunused-arguments"};
    build.insert(build.end(), flags.begin(), flags.end());
    build.insert(build.end(), san.begin(), san.end());
    build.insert(build.end(), link.begin(), link.end());
    const auto objects = compile_sources(o, sources, includes, san, work / ("src_" + suffix));
    if (!objects) return std::nullopt;
    build.insert(build.begin() + 2, objects->begin(), objects->end());
    if (run(build) != 0) return std::nullopt;
    return driver;
  };

  const auto da = build_one(impl_a, o.type, o.includes, o.links, o.sources, "a");
  const auto db = build_one(impl_b, type_b, o.includes_b.empty() ? o.includes : o.includes_b,
                            o.links_b.empty() ? o.links : o.links_b,
                            o.sources_b.empty() ? o.sources : o.sources_b, "b");
  if (!da || !db) {
    gate(4, "cross-impl differential", 1);
    return kGateFailed;
  }

  const fs::path rec_a = work / "a.rec";
  const fs::path rec_b = work / "b.rec";
  std::error_code stale;
  for (const char* file : {"a.rec", "b.rec", "diff.trace", "shared.trace", "stopped.trace", "stopped.trace.min"}) {
    fs::remove(work / file, stale);
  }
  static_cast<void>(
      run({da->string(), "--max-ops", o.max_ops, "--diff-judge", "--diff-record", o.seed, o.runs, rec_a.string()}));
  std::vector<std::string> record_b{db->string(), "--max-ops", o.max_ops, "--diff-record", o.seed, o.runs, rec_b.string()};
  if (o.spec_breaks) record_b.insert(record_b.begin() + 1, "--diff-judge");
  static_cast<void>(run(record_b));
  const auto ra = parse_steps(read_text(rec_a));
  const auto rb = parse_steps(read_text(rec_b));
  const std::uint64_t runs = std::stoull(o.runs);
  std::vector<std::string> seen_classes;
  const fs::path key_a = work / "key_a";
  const fs::path key_b = work / "key_b";
  for (const auto& dir : o.known) {
    std::error_code kec;
    for (const auto& entry : fs::directory_iterator(dir, kec)) {
      const std::string name = entry.path().filename().string();
      if (!name.ends_with(".trace") && !name.ends_with(".trace.min")) continue;
      if (run({da->string(), "--diff-key", entry.path().string(), key_a.string()}) != 0 ||
          run({db->string(), "--diff-key", entry.path().string(), key_b.string()}) != 0) {
        continue;
      }
      const auto ka = parse_steps(read_text(key_a));
      const auto kb = parse_steps(read_text(key_b));
      if (ka.size() != 1 || kb.size() != 1) continue;
      if (const auto cls = first_difference(ka[0].steps, kb[0].steps)) seen_classes.push_back(*cls);
    }
  }
  const std::size_t known_classes = seen_classes.size();
  std::vector<std::uint64_t> diverging;
  std::uint64_t skipped = 0;
  std::uint64_t excused = 0;
  std::uint64_t shared = 0;
  std::uint64_t first_shared = 0;
  int shared_verdict = 0;
  std::optional<std::uint64_t> stopped;
  bool stopped_both = false;
  for (std::uint64_t i = 0; i < runs; ++i) {
    const bool short_a = i >= ra.size();
    const bool short_b = i >= rb.size();
    if (short_a || short_b) {
      std::printf("styx: the recording of %s stopped at trace %llu, so later traces were not compared\n",
                  short_a && short_b ? "both implementations" : short_a ? name_a.c_str() : name_b.c_str(),
                  static_cast<unsigned long long>(i));
      stopped = i;
      stopped_both = short_a && short_b;
      break;
    }
    const auto cls = first_difference(ra[i].steps, rb[i].steps);
    if (!cls) {
      if (ra[i].verdict != 0) {
        ++shared;
        if (shared == 1) {
          first_shared = i;
          shared_verdict = ra[i].verdict;
        }
      }
      continue;
    }
    if (o.spec_breaks && ra[i].verdict == 0 && rb[i].verdict == 0) {
      ++excused;
      continue;
    }
    const auto hit = std::find(seen_classes.begin(), seen_classes.end(), *cls);
    if (hit != seen_classes.end()) {
      if (hit < seen_classes.begin() + static_cast<std::ptrdiff_t>(known_classes)) ++skipped;
    } else if (diverging.size() < o.keep_going) {
      seen_classes.push_back(*cls);
      diverging.push_back(i);
    }
  }
  if (skipped > 0) std::printf("styx: %llu traces hit known divergence classes\n", static_cast<unsigned long long>(skipped));
  if (excused > 0) {
    std::printf("styx: %llu divergent traces skipped because the spec accepts both sides\n",
                static_cast<unsigned long long>(excused));
  }
  if (shared > 0) {
    fs::path trace = work / "shared.trace";
    static_cast<void>(
        run({da->string(), "--max-ops", o.max_ops, "--diff-dump", o.seed, std::to_string(first_shared), trace.string()}));
    const fs::path transcript = work / "shared.impl";
    const fs::path smaller = trace.string() + ".min";
    std::error_code sec;
    fs::remove(transcript, sec);
    fs::remove(smaller, sec);
    static_cast<void>(run({da->string(), "--shrink", trace.string()}));
    if (fs::exists(smaller) && run({da->string(), "--replay-trace", smaller.string()}) == shared_verdict &&
        run({db->string(), "--replay-trace", smaller.string()}) == shared_verdict) {
      trace = smaller;
    }
    static_cast<void>(run({da->string(), "--replay-trace", trace.string(), "--impl-transcript", transcript.string()}));
    std::printf("styx: %llu traces where %s and %s agree with each other but both fail the check (exit %d)%s\n",
                static_cast<unsigned long long>(shared), name_a.c_str(), name_b.c_str(),
                shared_verdict, shared_verdict == 1 || shared_verdict == 2 ? "; check the spec first" : "");
    std::fflush(stdout);
    static_cast<void>(run({STYX_LAKE, "exe", "styx-codegen", "--explain", o.spec, trace.string(), transcript.string()},
                          lake_dir.string()));
    std::fflush(stdout);
  }
  bool stop_failed = false;
  if (const auto idx = stopped) {
    const fs::path trace = work / "stopped.trace";
    static_cast<void>(
        run({da->string(), "--max-ops", o.max_ops, "--diff-dump", o.seed, std::to_string(*idx), trace.string()}));
    if (!fs::exists(trace)) {
      std::printf("styx: %s stopped before it ran a trace\n", name_a.c_str());
      gate(4, "cross-impl differential", 1);
      return kGateFailed;
    }
    const int va = run({da->string(), "--replay-trace", trace.string()});
    const int vb = run({db->string(), "--replay-trace", trace.string()});
    if (va == 80 || va == 2 || vb == 80 || vb == 2) {
      std::printf("styx: the Lean oracle crashed or failed on trace %llu; fix the spec first (replay with %s --replay-trace %s)\n",
                  static_cast<unsigned long long>(*idx), da->c_str(), trace.c_str());
      stop_failed = true;
    } else if (stopped_both) {
      std::printf("styx: both implementations fail on trace %llu (A exit %d, B exit %d)\n",
                  static_cast<unsigned long long>(*idx), va, vb);
      std::fflush(stdout);
      static_cast<void>(run({da->string(), "--shrink", trace.string()}));
      std::printf("styx: replay with %s --replay-trace %s.min\n", da->c_str(), trace.c_str());
      stop_failed = true;
    } else {
      diverging.push_back(*idx);
    }
  }
  if (diverging.empty()) {
    gate(4, "cross-impl differential", stop_failed ? 1 : 0);
    if (stop_failed) return kGateFailed;
    std::printf(excused > 0 ? "styx: %llu traces, no divergence between %s and %s that the spec rejects\n"
                            : "styx: %llu traces, %s and %s agree\n",
                static_cast<unsigned long long>(runs), name_a.c_str(), name_b.c_str());
    return 0;
  }
  gate(4, "cross-impl differential", 1);
  const auto report = [&](std::uint64_t index, const fs::path& trace) {
    const fs::path raw = trace.string() + ".raw";
    static_cast<void>(
        run({da->string(), "--max-ops", o.max_ops, "--diff-dump", o.seed, std::to_string(index), raw.string()}));
    std::error_code sec;
    if (run({da->string(), "--diff-shrink", raw.string(), db->string(), trace.string()}) != 0) {
      fs::copy_file(raw, trace, fs::copy_options::overwrite_existing, sec);
    }
    fs::remove(raw, sec);
    const int va = run({da->string(), "--replay-trace", trace.string()});
    const int vb = run({db->string(), "--replay-trace", trace.string()});
    std::printf("styx: %s and %s diverge on trace %llu (A %s the spec, B %s the spec)\n", name_a.c_str(),
                name_b.c_str(), static_cast<unsigned long long>(index), va == 0 ? "matches" : "breaks",
                vb == 0 ? "matches" : "breaks");
    std::fflush(stdout);
    const auto explain = [&](const fs::path& driver, const std::string& name, const char* side) {
      const fs::path transcript = work / (std::string(side) + ".impl");
      std::error_code ec;
      fs::remove(transcript, ec);
      static_cast<void>(
          run({driver.string(), "--replay-trace", trace.string(), "--impl-transcript", transcript.string()}));
      std::printf("styx: spec vs %s\n", name.c_str());
      std::fflush(stdout);
      static_cast<void>(run({STYX_LAKE, "exe", "styx-codegen", "--explain", o.spec, trace.string(), transcript.string()},
                            lake_dir.string()));
      std::fflush(stdout);
    };
    explain(*da, name_a, "a");
    explain(*db, name_b, "b");
  };
  if (o.keep_going <= 1) {
    const fs::path trace = work / "diff.trace";
    report(diverging.front(), trace);
    std::printf("styx: replay with %s --replay-trace %s\n", da->c_str(), trace.c_str());
    return kGateFailed;
  }
  const fs::path dir = work / "distinct";
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir);
  for (std::size_t k = 0; k < diverging.size(); ++k) {
    std::printf("styx: distinct divergence %zu\n", k + 1);
    report(diverging[k], dir / (std::to_string(k + 1) + ".trace"));
  }
  std::printf("styx: %zu distinct divergence(s) in %s\n", diverging.size(), dir.c_str());
  return kGateFailed;
}

void explain_trace(const Options& o, const fs::path& driver, const fs::path& lake_dir, const fs::path& min) {
  const fs::path transcript = min.string() + ".impl";
  std::error_code ec;
  fs::remove(transcript, ec);
  static_cast<void>(run({driver.string(), "--replay-trace", min.string(), "--impl-transcript", transcript.string()}));
  std::printf("styx: minimal counterexample (spec vs implementation)\n");
  std::fflush(stdout);
  static_cast<void>(run({STYX_LAKE, "exe", "styx-codegen", "--explain", o.spec, min.string(), transcript.string()},
                        lake_dir.string()));
  std::printf("styx: replay with %s --replay-trace %s\n", driver.c_str(), min.c_str());
  std::fflush(stdout);
}

struct Minimal {
  std::string id;
  std::string actions;
  std::string text;
  std::size_t hits = 0;
  std::uintmax_t bytes = 0;
};

struct FailureGroup {
  std::string cls;
  std::vector<Minimal> members;
  std::size_t hits = 0;
};

std::vector<FailureGroup> read_groups(const fs::path& dir) {
  std::vector<FailureGroup> groups;
  std::ifstream in(dir / "index.tsv");
  for (std::string line; std::getline(in, line);) {
    const auto tab = line.find('\t');
    if (tab == std::string::npos) continue;
    const std::string id = line.substr(0, tab);
    const auto tab2 = std::min(line.find('\t', tab + 1), line.size());
    const std::string cls = line.substr(tab + 1, tab2 - tab - 1);
    const std::string actions = tab2 < line.size() ? line.substr(tab2 + 1) : std::string();
    auto group = std::ranges::find(groups, cls, &FailureGroup::cls);
    if (group == groups.end()) group = groups.insert(groups.end(), FailureGroup{cls, {}, 0});
    ++group->hits;
    auto member = std::ranges::find(group->members, id, &Minimal::id);
    if (member == group->members.end()) {
      std::error_code ec;
      const auto size = fs::file_size(dir / (id + ".trace.min"), ec);
      member = group->members.insert(group->members.end(), Minimal{id, actions, {}, 0, ec ? 0 : size});
    }
    ++member->hits;
  }
  for (auto& group : groups) {
    std::ranges::stable_sort(group.members, {}, &Minimal::bytes);
    std::vector<std::string> seen;
    std::ranges::stable_partition(group.members, [&](const Minimal& m) {
      if (std::ranges::find(seen, m.actions) != seen.end()) return false;
      seen.push_back(m.actions);
      return true;
    });
  }
  return groups;
}

void summarize(const Options& o, const fs::path& lake_dir, const fs::path& dir, std::vector<FailureGroup>& groups) {
  const fs::path list = dir / "summary.in";
  const fs::path lines = dir / "summary.out";
  {
    std::ofstream out(list);
    for (const auto& group : groups) {
      for (const auto& m : group.members) out << (dir / (m.id + ".trace.min")).string() << '\n';
    }
  }
  if (run({STYX_LAKE, "exe", "styx-codegen", "--summarize", o.spec, list.string(), lines.string()}, lake_dir.string()) != 0) {
    std::printf("styx: could not print the actions of each trace; replay the trace files instead\n");
  }
  std::ifstream in(lines);
  for (auto& group : groups) {
    for (auto& m : group.members) std::getline(in, m.text);
  }
  std::error_code ec;
  fs::remove(list, ec);
  fs::remove(lines, ec);
}

void report_undocumented(const Options& o, const fs::path& lake_dir, const fs::path& dir) {
  auto gaps = read_groups(dir);
  if (gaps.empty()) return;
  summarize(o, lake_dir, dir, gaps);
  std::printf("styx: %zu difference(s) where the spec says the docs are silent; not failures\n", gaps.size());
  for (const auto& gap : gaps) {
    const auto& lead = gap.members.front();
    std::printf("  %zux  %s\n      %s.trace.min  %s\n", gap.hits, gap.cls.c_str(), lead.id.c_str(), lead.text.c_str());
  }
  std::printf("styx: a trace stops at the first such difference, so later steps in it were not checked (traces in %s)\n",
              dir.c_str());
  std::fflush(stdout);
}

void report_groups(const Options& o, const fs::path& driver, const fs::path& lake_dir, const fs::path& dir) {
  constexpr std::size_t kListed = 10;
  auto groups = read_groups(dir);
  summarize(o, lake_dir, dir, groups);
  std::ofstream all(dir / "groups.txt");
  std::size_t distinct = 0;
  for (std::size_t g = 0; g < groups.size(); ++g) {
    auto& group = groups[g];
    distinct += group.members.size();
    all << "group " << g + 1 << ": " << group.cls << " (" << group.hits << " failures)\n";
    for (const auto& m : group.members) all << "  " << m.id << ".trace.min  " << m.hits << "x  " << m.text << '\n';
  }
  all.close();
  for (std::size_t g = 0; g < groups.size(); ++g) {
    const auto& group = groups[g];
    std::printf("styx: failure group %zu: %s (%zu failures, %zu distinct minimal)\n", g + 1, group.cls.c_str(),
                group.hits, group.members.size());
    const fs::path lead = dir / (group.members.front().id + ".trace.min");
    if (group.cls.starts_with("exit 80:")) {
      std::printf("styx: replay with %s --replay-trace %s\n", driver.c_str(), lead.c_str());
    } else {
      explain_trace(o, driver, lake_dir, lead);
    }
    if (group.members.size() == 1) continue;
    std::printf("styx: also in group %zu, possibly from another cause\n", g + 1);
    const std::size_t shown = std::min(group.members.size(), kListed + 1);
    for (std::size_t i = 1; i < shown; ++i) {
      const auto& m = group.members[i];
      std::printf("  %s.trace.min  %zux  %s\n", m.id.c_str(), m.hits, m.text.c_str());
    }
    if (shown < group.members.size()) {
      std::printf("  %zu more in %s\n", group.members.size() - shown, (dir / "groups.txt").c_str());
    }
  }
  std::vector<std::size_t> order(groups.size());
  std::iota(order.begin(), order.end(), std::size_t{0});
  std::ranges::stable_sort(order, std::ranges::greater{}, [&](std::size_t g) { return groups[g].hits; });
  std::printf("styx: failure groups, most frequent first\n");
  for (const std::size_t g : order) {
    std::printf("  group %zu  %zux  %s\n", g + 1, groups[g].hits, groups[g].cls.c_str());
  }
  std::printf("styx: %zu distinct minimal failure(s) in %zu group(s), listed in %s\n", distinct, groups.size(),
              (dir / "groups.txt").c_str());
}

std::string exit_name(int rc) {
  switch (rc) {
    case 2: return "oracle error";
    case 77:
    case 78: return "AddressSanitizer or UndefinedBehaviorSanitizer report";
    case 79: return "crash or uncaught exception";
    case 80: return "Lean oracle crash, so fix the spec first";
    default: return "failure";
  }
}

void report_sides(const fs::path& dir) {
  constexpr std::size_t kListed = 10;
  const auto groups = read_groups(dir);
  std::vector<std::string> known;
  std::ifstream triaged(dir / "known.txt");
  for (std::string line; std::getline(triaged, line);) known.push_back(line);
  std::vector<std::string> sides;
  std::ifstream in(dir / "side.tsv");
  for (std::string line; std::getline(in, line);) {
    const auto tab = line.find('\t');
    if (tab == std::string::npos) continue;
    const std::string cls = line.substr(tab + 1);
    if (std::ranges::find(groups, cls, &FailureGroup::cls) != groups.end() || std::ranges::find(known, cls) != known.end()) continue;
    std::string text = line.substr(0, tab) + "  " + cls;
    if (cls.starts_with("exit ")) {
      text += ": " + exit_name(std::stoi(cls.substr(5)));
      const auto same = std::ranges::find_if(groups, [&](const FailureGroup& g) { return g.cls.starts_with(cls + ":"); });
      if (same != groups.end()) text += " (same exit code as group " + std::to_string(same - groups.begin() + 1) + ")";
    }
    sides.push_back(text);
  }
  if (sides.empty()) return;
  std::ofstream all(dir / "groups.txt", std::ios::app);
  all << "seen only while shrinking\n";
  for (const auto& side : sides) all << "  " << side << '\n';
  std::printf("styx: %zu more failure class(es) seen only while shrinking, not counted above; each is a side effect or another bug\n",
              sides.size());
  for (std::size_t i = 0; i < std::min(sides.size(), kListed); ++i) std::printf("  %s\n", sides[i].c_str());
  if (sides.size() > kListed) std::printf("  %zu more in %s\n", sides.size() - kListed, (dir / "groups.txt").c_str());
}

template <class F>
void add_minimal(const fs::path& dir, const std::string& minimal, F class_of) {
  std::string id;
  std::size_t count = 0;
  for (const auto& entry : fs::directory_iterator(dir)) {
    const std::string name = entry.path().filename().string();
    if (!name.ends_with(".trace.min") || name.starts_with("attempt")) continue;
    ++count;
    if (read_text(entry.path()) == minimal) id = name.substr(0, name.find('.'));
  }
  if (id.empty()) {
    id = std::to_string(count + 1);
    std::ofstream(dir / (id + ".trace.min"), std::ios::binary) << minimal;
  }
  std::ofstream(dir / "index.tsv", std::ios::app) << id << '\t' << class_of(id) << "\t\n";
}

bool is_known(const std::vector<std::string>& dirs, const std::string& minimal) {
  for (const auto& known : dirs) {
    for (const auto& entry : fs::directory_iterator(known)) {
      if (entry.path().string().ends_with(".trace.min") && read_text(entry.path()) == minimal) return true;
    }
  }
  return false;
}

int run_collect(const Options& o, const fs::path& driver, const fs::path& lake_dir, const fs::path& work) {
  const fs::path dir = work / "distinct";
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir);
  const std::uint64_t base = std::stoull(o.seed);
  int first = 0;
  bool finished = false;
  for (std::size_t attempt = 0; attempt <= o.keep_going * 4; ++attempt) {
    const fs::path art = dir / "attempt.trace";
    const fs::path art_min = art.string() + ".min";
    fs::remove(art, ec);
    fs::remove(art_min, ec);
    const int rc = run({driver.string(), "--seed", std::to_string(base + attempt * 1000003U), "--runs", o.runs, "--max-ops",
                        o.max_ops, "--artifact", art.string(), "--undocumented", (work / "undocumented").string(), "--collect", dir.string(), std::to_string(o.keep_going)},
                       std::nullopt, triage_env(o));
    if (first == 0) first = rc;
    if (fs::exists(dir / "pending.trace")) {
      std::string cls = read_text(dir / "pending.class");
      cls.erase(std::min(cls.find('\n'), cls.size()));
      const std::string pending = read_text(dir / "pending.trace");
      const bool triaged = is_known(o.known, pending);
      if (triaged && !fs::exists(art)) cls = "exit " + std::to_string(rc) + ": stopped while shrinking a known failure";
      if (triaged && fs::exists(art)) {
        std::ofstream(dir / "known.txt", std::ios::app) << cls << '\n';
      } else {
        add_minimal(dir, pending, [&](const std::string&) { return cls; });
      }
      fs::remove(dir / "pending.trace", ec);
      fs::remove(dir / "pending.class", ec);
    }
    if (!fs::exists(art)) {
      finished = rc == 0 || rc == 1 || rc == 4 || rc == 5;
      break;
    }
    static_cast<void>(run({driver.string(), "--shrink", art.string(), "--sides", dir.string()}));
    add_minimal(dir, read_text(fs::exists(art_min) ? art_min : art), [&](const std::string& id) {
      return "exit " + std::to_string(rc) + ": " + exit_name(rc) + " (trace " + id + ")";
    });
    if (read_groups(dir).size() >= o.keep_going) break;
  }
  fs::remove(dir / "attempt.trace", ec);
  fs::remove(dir / "attempt.trace.min", ec);
  if (first == 0) {
    report_sides(dir);
    return 0;
  }
  gate(4, "differential fuzz", first);
  report_groups(o, driver, lake_dir, dir);
  report_sides(dir);
  if (read_groups(dir).size() >= o.keep_going) {
    std::printf("styx: search incomplete: it stopped at the --keep-going limit of %zu groups; other failures may remain\n",
                o.keep_going);
  } else if (!finished) {
    std::printf("styx: search incomplete: no pass ran all %s traces, because each one crashed first; other failures may remain\n",
                o.runs.c_str());
  }
  return first;
}

std::optional<std::string> known_in(const fs::path& work, const std::vector<std::string>& dirs, bool cleans_distinct) {
  const fs::path root = fs::canonical(work);
  for (const auto& dir : dirs) {
    const fs::path rel = fs::canonical(dir).lexically_relative(root);
    const std::string top = rel.empty() ? std::string() : rel.begin()->string();
    if (top == "." || top == "undocumented" || (cleans_distinct && top == "distinct")) return dir;
  }
  return std::nullopt;
}

int check(const Options& o) {
  const std::string snake = snake_name(o.spec);
  const fs::path work = fs::absolute(o.work.value_or("styx-work/" + snake));
  const fs::path gen = work / "gen";
  const fs::path impl = fs::absolute(o.impl);
  const fs::path oracle_dir = o.spec_root ? work : fs::path(STYX_BUILD_DIR);
  const fs::path oracle = oracle_dir / ("libstyx_oracle_" + snake + std::string(STYX_SHLIB_EXT));
  const fs::path lake_dir = o.spec_root ? work / "lake" : fs::path(STYX_SOURCE_DIR);
  fs::create_directories(work);
  if (const auto known = known_in(work, o.known, o.keep_going > 1)) {
    std::fprintf(stderr, "styx: --known %s would be overwritten by this run; copy it elsewhere first\n", known->c_str());
    return kUsage;
  }
  const fs::path marker = work / ".styx-work";
  const bool made_by_styx = fs::exists(marker) || fs::exists(gen / (snake + "_contract.hpp"));
  for (const char* cleaned : {"distinct", "undocumented", "fuzz"}) {
    if (made_by_styx || !fs::exists(work / cleaned)) continue;
    std::fprintf(stderr, "styx: %s was not made by styx and would be deleted; pass another --work directory\n",
                 (work / cleaned).c_str());
    return kUsage;
  }
  write_text_if_changed(marker, "");
  if (!fs::exists(impl)) {
    std::fprintf(stderr, "styx: implementation header %s not found\n", impl.c_str());
    return kUsage;
  }
  if (o.spec_root) {
    std::string rel = spec_module(o.spec);
    std::replace(rel.begin(), rel.end(), '.', '/');
    const fs::path source = fs::path(*o.spec_root) / (rel + ".lean");
    if (rel.empty() || !fs::exists(source)) {
      std::fprintf(stderr, "styx: spec module source %s not found\n", source.c_str());
      return kUsage;
    }
  } else if (!fs::exists(oracle)) {
    std::fprintf(stderr, "styx: no oracle library for %s (expected %s)\n", o.spec.c_str(), oracle.c_str());
    return kUsage;
  }

  const fs::path styx_codegen_bin = fs::path(STYX_SOURCE_DIR) / ".lake" / "build" / "bin" / "styx-codegen";
  int rc = 0;
  if (!o.spec_root || !fs::exists(styx_codegen_bin)) rc = run({STYX_LAKE, "build"}, STYX_SOURCE_DIR);
  if (rc == 0 && o.spec_root) rc = build_external(o, *o.spec_root, snake, lake_dir, gen, oracle);
  if (rc == 0 && !o.spec_root) rc = run_codegen({STYX_LAKE, "exe", "styx-codegen", o.spec, gen.string()}, STYX_SOURCE_DIR, gen);
  if (!gate(1, "spec proof + audit", rc)) return kGateFailed;

  if (!o.impl_b.empty()) return run_diff(o, gen, snake, oracle_dir, lake_dir, work);

  const fs::path contract_tu = work / "contract_check.cpp";
  write_text_if_changed(contract_tu, "#include \"" + impl.string() + "\"\n#include \"" + snake + "_contract.hpp\"\n\n" +
                                         "static_assert(styx::" + snake + "::Implementation<" + o.type + ">);\n");
  const auto flags = common_flags(o, gen, impl.parent_path(), o.includes);
  std::vector<std::string> compile{STYX_CXX, "-fsyntax-only", contract_tu.string()};
  compile.insert(compile.end(), flags.begin(), flags.end());
  const std::string cxx = fs::exists(STYX_CXX) ? fs::canonical(STYX_CXX).string() : std::string(STYX_CXX);
  const char* const unchanged = " (unchanged since the last run)";
  const CachedStep contract(work, "contract", compile, compile, {cxx});
  const bool contract_fresh = contract.fresh();
  if (!gate(2, "contract compile", contract_fresh ? 0 : contract.finish(run(compile)), contract_fresh ? unchanged : "")) {
    return kGateFailed;
  }

  std::string impl_regex;
  for (const char ch : impl.filename().string()) {
    if (ch == '.' || ch == '+' || ch == '*' || ch == '?' || ch == '(' || ch == ')' || ch == '[' || ch == ']' ||
        ch == '{' || ch == '}' || ch == '^' || ch == '$' || ch == '|' || ch == '\\') {
      impl_regex.push_back('\\');
    }
    impl_regex.push_back(ch);
  }
  std::vector<std::string> tidy{STYX_CLANG_TIDY, "--quiet", std::string("--config-file=") + STYX_SOURCE_DIR + "/.clang-tidy",
                                "--header-filter=" + impl_regex + "$"};
  if (o.adapter) tidy.emplace_back("--checks=-performance-*,-bugprone-unchecked-optional-access,-bugprone-suspicious-include");
  tidy.insert(tidy.end(), {contract_tu.string(), "--"});
  tidy.insert(tidy.end(), flags.begin(), flags.end());
  auto lint_scan = compile;
  lint_scan.emplace_back("-D__clang_analyzer__");
  const CachedStep lint(work, "lint", lint_scan, tidy, {STYX_CLANG_TIDY, std::string(STYX_SOURCE_DIR) + "/.clang-tidy"});
  const bool lint_fresh = lint.fresh();
  if (!gate(3, "safe-subset lint", lint_fresh ? 0 : lint.finish(run(tidy)), lint_fresh ? unchanged : "")) return kGateFailed;

  if (o.threads > 1) return run_concurrent(o, impl, snake, flags, oracle_dir, lake_dir, work);

  const fs::path driver_tu = work / "driver.cpp";
  write_text_if_changed(
      driver_tu,
      "#include \"" + impl.string() + "\"\n#include \"" + snake + "_harness.hpp\"\n#include \"styx_check.hpp\"\n\n" +
          "using StyxHarness = styx::" + snake + "::Harness;\nusing StyxImpl = " + o.type + ";\n\n" +
          "std::vector<std::uint8_t> styx::" + snake + "::spec_input(const spec::Op& op) {\n" +
          "  return styx::check::spec_input(styx::encode_bytes(op));\n}\n\n" +
          "#if defined(STYX_LIBFUZZER)\n" +
          "extern \"C\" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {\n" +
          "  return styx::check::fuzz_one<StyxHarness, StyxImpl>(data, size, " + o.max_ops + ");\n}\n" +
          "#else\nint main(int argc, char** argv) { return styx::check::main<StyxHarness, StyxImpl>(argc, argv); }\n#endif\n\n" +
          "extern \"C\" const char* __asan_default_options() { return \"detect_leaks=0:alloc_dealloc_mismatch=0:abort_on_error=0:exitcode=77\"; }\n" +
          "extern \"C\" const char* __ubsan_default_options() { return \"halt_on_error=1:abort_on_error=0:exitcode=78:print_stacktrace=1\"; }\n");
  std::vector<std::string> san{"-O1", "-g", "-fno-omit-frame-pointer", "-fno-sanitize-recover=all", "-DSTYX_SANITIZED",
                               "-D_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_EXTENSIVE", "-D_GLIBCXX_ASSERTIONS"};
  if (o.forbid_allocs) san.emplace_back("-DSTYX_FORBID_ALLOCS");
  std::vector<std::string> link{
      "-L" + oracle_dir.string(), "-lstyx_oracle_" + snake,
#if defined(__APPLE__)
      "-Wl,-rpath," + oracle_dir.string(), "-Wl,-rpath," + std::string(STYX_LEAN_LIBDIR)
#else
      "-Wl,-rpath," + oracle_dir.string() + ":" + STYX_LEAN_LIBDIR
#endif
  };
  for (const auto& l : o.links) link.push_back(fs::exists(l) ? fs::absolute(l).string() : l);
  const fs::path driver = work / "driver";
  const fs::path fuzzer = work / "fuzzer";
  const fs::path fuzzer_log = work / "fuzzer_build.log";
  const bool wants_fuzzer = o.backend == "libfuzzer" ||
                            (o.backend == "hybrid" && fs::exists(STYX_FUZZER_RT) && o.fuzz_runs != "0");
  BackgroundJob fuzzer_build;
  std::optional<CachedStep> fuzzer_step;
  bool fuzzer_fresh = false;
  const auto linked = [&](const std::vector<std::string>& objects) {
    std::vector<std::string> inputs{cxx};
    inputs.insert(inputs.end(), objects.begin(), objects.end());
    for (const auto& l : o.links) {
      inputs.push_back(has_own_content(l) ? fs::absolute(l).string() : std::string());
    }
    return inputs;
  };
  if (wants_fuzzer) {
#if defined(__APPLE__)
    std::vector<std::string> fbuild{STYX_CXX, driver_tu.string(), "-o", fuzzer.string(),
                                    "-fsanitize=fuzzer,address,undefined", "-DSTYX_LIBFUZZER"};
    fbuild.insert(fbuild.end(), flags.begin(), flags.end());
    fbuild.insert(fbuild.end(), san.begin(), san.end());
    fbuild.insert(fbuild.end(), link.begin(), link.end());
#else
    std::vector<std::string> fbuild{STYX_CXX, driver_tu.string(), "-o", fuzzer.string(),
                                    "-fsanitize=fuzzer-no-link,address,undefined", "-DSTYX_LIBFUZZER"};
    fbuild.insert(fbuild.end(), flags.begin(), flags.end());
    fbuild.insert(fbuild.end(), san.begin(), san.end());
    fbuild.insert(fbuild.end(), link.begin(), link.end());
    fbuild.insert(fbuild.end(), {"-Wl,--whole-archive", STYX_FUZZER_RT, "-Wl,--no-whole-archive", STYX_LIBSTDCXX});
#endif
    std::vector<std::string> fsan = san;
    fsan.emplace_back("-fsanitize=fuzzer-no-link,address,undefined");
    const auto objects = compile_sources(o, o.sources, o.includes, fsan, work / "src_fuzz");
    if (!objects) {
      gate(4, "differential fuzz", 1);
      return kGateFailed;
    }
    fbuild.insert(fbuild.begin() + 2, objects->begin(), objects->end());
    auto inputs = linked(*objects);
    inputs.emplace_back(STYX_FUZZER_RT);
    fuzzer_step.emplace(work, "fuzzer", fbuild, fbuild, inputs, std::vector<std::string>{fuzzer.string()});
    fuzzer_fresh = fuzzer_step->fresh();
    if (!fuzzer_fresh) fuzzer_build.start(fbuild, fuzzer_log.string());
  }
  const auto finish_fuzzer_build = [&]() -> int {
    if (fuzzer_fresh) return 0;
    if (!fuzzer_build.started()) return wants_fuzzer ? 127 : 0;
    const int frc = fuzzer_step->finish(fuzzer_build.wait());
    if (frc != 0) std::fputs(read_text(fuzzer_log).c_str(), stderr);
    return frc;
  };
  std::vector<std::string> build{STYX_CXX, driver_tu.string(), "-o", driver.string(), "-fsanitize=address,undefined"};
  build.insert(build.end(), flags.begin(), flags.end());
  build.insert(build.end(), san.begin(), san.end());
  build.insert(build.end(), link.begin(), link.end());
  san.emplace_back("-fsanitize=address,undefined");
  const auto objects = compile_sources(o, o.sources, o.includes, san, work / "src");
  if (objects) build.insert(build.begin() + 2, objects->begin(), objects->end());
  const CachedStep driver_step(work, "driver", build, build, linked(objects.value_or(std::vector<std::string>{})), {driver.string()});
  const bool driver_fresh = objects && driver_step.fresh();
  if (driver_fresh) std::printf("styx: reusing the driver built by the last run\n");
  if (!objects || (!driver_fresh && driver_step.finish(run(build)) != 0)) {
    static_cast<void>(fuzzer_build.wait());
    gate(4, "differential fuzz", 1);
    return kGateFailed;
  }
  const fs::path artifact = work / "failure.trace";
  const fs::path gaps = work / "undocumented";
  std::error_code ec;
  fs::remove(artifact, ec);
  fs::remove(artifact.string() + ".min", ec);
  fs::remove_all(gaps, ec);
  fs::create_directories(gaps);

  const auto run_libfuzzer_pass = [&](const std::string& fuzz_budget) -> int {
    if (finish_fuzzer_build() != 0) return kGateFailed;
    const fs::path corpus = work / "fuzz";
    fs::remove_all(corpus, ec);
    fs::create_directories(corpus);
    int frc = run({fuzzer.string(), "-runs=" + fuzz_budget, "-seed=" + o.seed, "-max_len=4096",
                   "-artifact_prefix=" + corpus.string() + "/"});
    if (frc != 0) {
      const auto crash = first_crash(corpus);
      if (crash && run({fuzzer.string(), crash->string()}, std::nullopt, {"STYX_CONVERT_TO=" + artifact.string()}) == 0 &&
          fs::exists(artifact)) {
        frc = run({driver.string(), "--shrink", artifact.string()});
      }
      if (frc == 0) frc = 1;
    }
    return frc;
  };

  if (o.keep_going > 1 && o.backend != "libfuzzer") {
    rc = run_collect(o, driver, lake_dir, work);
    if (rc != 0 && wants_fuzzer) std::printf("styx: the libFuzzer pass did not run, because the PRNG pass found failures\n");
    report_undocumented(o, lake_dir, gaps);
    if (rc != 0) return rc;
    if (o.backend == "hybrid" && !(o.known.empty() && o.known_classes.empty())) {
      std::printf("styx: --known and --known-class apply to the PRNG backend; skipping the libFuzzer pass\n");
    } else if (o.backend == "hybrid" && fs::exists(STYX_FUZZER_RT) && o.fuzz_runs != "0") {
      rc = run_libfuzzer_pass(o.fuzz_runs);
    }
  } else if (o.backend == "prng" || o.backend == "hybrid") {
    rc = run({driver.string(), "--seed", o.seed, "--runs", o.runs, "--max-ops", o.max_ops, "--artifact", artifact.string(),
              "--undocumented", gaps.string()},
             std::nullopt, triage_env(o));
    report_undocumented(o, lake_dir, gaps);
    if ((rc == 77 || rc == 78 || rc == 79 || rc == 80) && fs::exists(artifact)) {
      static_cast<void>(run({driver.string(), "--shrink", artifact.string()}));
    }
    if (rc == 0 && o.backend == "hybrid" && !(o.known.empty() && o.known_classes.empty())) {
      std::printf("styx: --known and --known-class apply to the PRNG backend; skipping the libFuzzer pass\n");
    } else if (rc == 0 && o.backend == "hybrid" && fs::exists(STYX_FUZZER_RT) && o.fuzz_runs != "0") {
      rc = run_libfuzzer_pass(o.fuzz_runs);
    }
  } else {
    rc = run_libfuzzer_pass(o.runs);
  }
  static_cast<void>(fuzzer_build.wait());
  gate(4, "differential fuzz", rc);
  if (rc != 0 && o.keep_going > 1) std::printf("styx: --keep-going applies to the PRNG pass; libFuzzer stops at its first failure\n");
  const fs::path minimal = artifact.string() + ".min";
  if (rc == 80 && fs::exists(minimal)) {
    std::printf("styx: the Lean oracle crashed on this trace, so the spec needs fixing (for example, recursion too deep "
                "for the native stack); the implementation was not at fault\n");
    std::printf("styx: replay with %s --replay-trace %s\n", driver.c_str(), minimal.c_str());
  } else if (rc != 0 && fs::exists(minimal)) {
    explain_trace(o, driver, lake_dir, minimal);
  }
  return rc;
}

std::string replace_all(std::string text, std::string_view from, std::string_view to) {
  for (std::size_t at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size())) {
    text.replace(at, from.size(), to);
  }
  return text;
}

int scaffold(std::string_view kind, const std::string& name, const fs::path& dir) {
  const bool ok_name = !name.empty() && std::isupper(static_cast<unsigned char>(name.front())) != 0 &&
                       std::ranges::all_of(name, [](char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0; });
  if (!ok_name) {
    std::fprintf(stderr, "styx new: name must match [A-Z][A-Za-z0-9]*\n");
    return kUsage;
  }
  const std::string snake = snake_name(name + ".spec");
  const fs::path templates = fs::path(STYX_SOURCE_DIR) / "templates" / std::string(kind);
  const fs::path lean_out = dir / (name + ".lean");
  const fs::path hpp_out = dir / (snake + ".hpp");
  for (const fs::path& p : {lean_out, hpp_out}) {
    if (fs::exists(p)) {
      std::fprintf(stderr, "styx new: %s already exists\n", p.c_str());
      return kUsage;
    }
  }
  fs::create_directories(dir);
  for (const auto& [src, dst] : {std::pair{templates / "Name.lean", lean_out}, std::pair{templates / "name.hpp", hpp_out}}) {
    if (!fs::exists(src)) throw std::runtime_error("missing template " + src.string());
    write_text_if_changed(dst, replace_all(replace_all(read_text(src), "@Name@", name), "@name@", snake));
  }
  std::printf("styx new: wrote %s and %s\nnext: styx check %s.spec --spec-root %s --impl %s --type %s_adapter::Adapter\n",
              lean_out.c_str(), hpp_out.c_str(), name.c_str(), dir.c_str(), hpp_out.c_str(), snake.c_str());
  return 0;
}

int usage() {
  std::fprintf(stderr,
               "usage: styx new parser|machine <Name> [--dir DIR]\n"
               "       styx check <Spec.decl> --impl <header> --type <C++ type> [--backend hybrid|prng|libfuzzer]\n"
               "                  [--threads N] [--linearize-steps N] [--deadlock-timeout MS]\n"
               "                  [--sched portfolio|pct|contention] [--pct-depth N]\n"
               "                  [--runs N] [--fuzz-runs N] [--seed N] [--max-ops N] [--keep-going N] [--forbid-allocs]\n"
               "                  [--work DIR] [--spec-root DIR] [-D NAME[=VALUE]]... [-I DIR]...\n"
               "                  [--link FILE|FLAG]... [--source FILE]... [--stdlib libc++|libstdc++] [--adapter]\n"
               "                  [--known DIR]... [--known-class TEXT]... [--impl-b HDR [--type-b T] [--include-b DIR]... [--link-b FILE|FLAG]...\n"
               "                  [--source-b FILE]...\n"
               "                  [--spec-breaks]]\n");
  return kUsage;
}

}

int main(int argc, char** argv) try {
  const std::vector<std::string_view> args(argv + 1, argv + argc);
  if (args.size() >= 3 && args[0] == "new" && (args[1] == "parser" || args[1] == "machine")) {
    if (args.size() == 3) return scaffold(args[1], std::string(args[2]), fs::path("."));
    if (args.size() == 5 && args[3] == "--dir") return scaffold(args[1], std::string(args[2]), fs::path(args[4]));
    return usage();
  }
  if (args.size() < 2 || args[0] != "check") return usage();
  Options o;
  o.spec = std::string(args[1]);
  for (std::size_t i = 2; i < args.size(); ++i) {
    const std::string_view a = args[i];
    if (a == "--forbid-allocs") {
      o.forbid_allocs = true;
      continue;
    }
    if (a == "--adapter") {
      o.adapter = true;
      continue;
    }
    if (a == "--spec-breaks") {
      o.spec_breaks = true;
      continue;
    }
    if (i + 1 >= args.size()) return usage();
    const std::string v(args[++i]);
    if (a == "--impl") {
      o.impl = v;
    } else if (a == "--type") {
      o.type = v;
    } else if (a == "--backend" && (v == "hybrid" || v == "prng" || v == "libfuzzer")) {
      o.backend = v;
    } else if (a == "--runs") {
      o.runs = v;
      o.runs_set = true;
    } else if (a == "--fuzz-runs") {
      o.fuzz_runs = v;
    } else if (a == "--seed") {
      o.seed = v;
    } else if (a == "--max-ops") {
      o.max_ops = v;
      o.max_ops_set = true;
    } else if (a == "--threads") {
      const auto n = parse_u64(v);
      if (!n || *n < 1 || *n > 64) return usage();
      o.threads = static_cast<std::size_t>(*n);
    } else if (a == "--linearize-steps") {
      o.linearize_steps = v;
    } else if (a == "--deadlock-timeout") {
      const auto ms = parse_u64(v);
      if (!ms || *ms < 1) return usage();
      o.deadlock_timeout = v;
      o.deadlock_timeout_set = true;
    } else if (a == "--sched" && (v == "portfolio" || v == "pct" || v == "contention")) {
      o.sched = v;
      o.sched_set = true;
    } else if (a == "--pct-depth") {
      const auto d = parse_u64(v);
      if (!d || *d > 16U) return usage();
      o.pct_depth = v;
      o.pct_depth_set = true;
    } else if (a == "--keep-going") {
      const auto n = parse_u64(v);
      if (!n) return usage();
      o.keep_going = std::max<std::size_t>(1, static_cast<std::size_t>(*n));
    } else if (a == "--work") {
      o.work = v;
    } else if (a == "--spec-root") {
      o.spec_root = v;
    } else if (a == "-D") {
      o.defines.push_back(v);
    } else if (a == "-I") {
      o.includes.push_back(v);
    } else if (a == "--link") {
      o.links.push_back(v);
    } else if (a == "--source") {
      o.sources.push_back(v);
    } else if (a == "--source-b") {
      o.sources_b.push_back(v);
    } else if (a == "--stdlib" && (v == "libc++" || v == "libstdc++")) {
      o.stdlib = v;
    } else if (a == "--impl-b") {
      o.impl_b = v;
    } else if (a == "--type-b") {
      o.type_b = v;
    } else if (a == "--include-b") {
      o.includes_b.push_back(v);
    } else if (a == "--link-b") {
      o.links_b.push_back(v);
    } else if (a == "--known-class") {
      o.known_classes.emplace_back(v);
    } else if (a == "--known") {
      o.known.push_back(fs::absolute(v).string());
    } else {
      return usage();
    }
  }
  if (o.impl.empty() || o.type.empty() || !valid_spec_name(o.spec)) return usage();
  if (!o.known_classes.empty() && (o.backend == "libfuzzer" || o.threads > 1 || !o.impl_b.empty())) {
    std::fprintf(stderr, "styx: --known-class needs the prng or hybrid backend, one thread, and one implementation\n");
    return kUsage;
  }
  if (!o.known.empty() && o.backend == "libfuzzer") {
    std::fprintf(stderr, "styx: --known needs the prng or hybrid backend\n");
    return kUsage;
  }
  for (const auto* dirs : {&o.includes, &o.includes_b}) {
    for (const auto& d : *dirs) {
      if (fs::is_directory(d)) continue;
      std::fprintf(stderr, "styx: include directory %s not found\n", fs::absolute(d).c_str());
      return kUsage;
    }
  }
  for (const auto* files : {&o.sources, &o.sources_b}) {
    for (const auto& f : *files) {
      if (fs::is_regular_file(f)) continue;
      std::fprintf(stderr, "styx: source file %s not found\n", fs::absolute(f).c_str());
      return kUsage;
    }
  }
  for (const auto& d : o.known) {
    if (!fs::is_directory(d)) {
      std::fprintf(stderr, "styx: --known directory %s not found\n", d.c_str());
      return kUsage;
    }
  }
  for (const std::string& n : {o.runs, o.fuzz_runs, o.seed, o.max_ops, o.linearize_steps}) {
    if (!parse_u64(n)) return usage();
  }
  if (o.deadlock_timeout_set && o.threads <= 1) {
    std::fprintf(stderr, "styx: --deadlock-timeout requires --threads > 1\n");
    return kUsage;
  }
  if ((o.sched_set || o.pct_depth_set) && o.threads <= 1) {
    std::fprintf(stderr, "styx: %s requires --threads > 1\n", o.sched_set ? "--sched" : "--pct-depth");
    return kUsage;
  }
  if (o.threads > 1) {
    if (!o.impl_b.empty()) {
      std::fprintf(stderr, "styx: --threads > 1 cannot be combined with --impl-b\n");
      return kUsage;
    }
    if (o.keep_going > 1) {
      std::fprintf(stderr, "styx: --threads > 1 cannot be combined with --keep-going > 1\n");
      return kUsage;
    }
    if (!o.known.empty()) {
      std::fprintf(stderr, "styx: --threads > 1 cannot be combined with --known\n");
      return kUsage;
    }
    if (o.backend == "libfuzzer") {
      std::fprintf(stderr, "styx: --threads > 1 cannot be combined with --backend libfuzzer\n");
      return kUsage;
    }
  }
  return check(o);
} catch (const std::exception& e) {
  std::fprintf(stderr, "styx: %s\n", e.what());
  return kGateFailed;
}
