# syntax=docker/dockerfile:1
#
# Stages:
#   toolchain  dev/CI environment (clang-18 + Lean), non-root. `docker build --target toolchain .`
#   build      builds and runs the full test suite; a failing proof or test fails the image build
#   runtime    default target: minimal image holding only the built binary + shared libs

# Pinned by digest; bump together with the tag.
ARG BASE_IMAGE=ubuntu:24.04@sha256:168a88cc61bdd95c8f871e3903d4e0a525e340c2b28a70dadd6d1503ecc7c391

FROM ${BASE_IMAGE} AS toolchain

# Must match ./lean-toolchain (checked in the build stage).
ARG LEAN_VERSION=4.36.0
ARG LEAN_SHA256=2b7ab1ed8b92d2e6abfaf41344823b510064dbc9c0260cac73eb496ab2dea6eb

RUN apt-get update && apt-get install -y --no-install-recommends \
      ca-certificates curl git zstd cmake ninja-build \
      clang-18 clang-tidy-18 lld-18 llvm-18 libclang-rt-18-dev \
    && rm -rf /var/lib/apt/lists/*

# Direct, checksum-verified release download instead of `curl | sh` (elan).
RUN curl --proto '=https' --tlsv1.2 -fsSL -o /tmp/lean.tar.zst \
      "https://github.com/leanprover/lean4/releases/download/v${LEAN_VERSION}/lean-${LEAN_VERSION}-linux.tar.zst" \
    && echo "${LEAN_SHA256}  /tmp/lean.tar.zst" | sha256sum -c - \
    && mkdir -p /opt/lean \
    && tar --zstd -xf /tmp/lean.tar.zst -C /opt/lean --strip-components=1 --no-same-owner \
    && rm /tmp/lean.tar.zst \
    && /opt/lean/bin/lean --version

ENV PATH="/opt/lean/bin:${PATH}" CC=clang-18 CXX=clang++-18

RUN useradd --create-home --uid 10001 --shell /usr/sbin/nologin styx
USER styx
WORKDIR /home/styx/src

FROM toolchain AS build
ARG LEAN_VERSION
COPY --chown=styx:styx . .
RUN grep -qx "leanprover/lean4:v${LEAN_VERSION}" lean-toolchain \
      || { echo "Dockerfile LEAN_VERSION != lean-toolchain" >&2; exit 1; }
RUN cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
    && cmake --build build \
    && clang-tidy-18 -p build cpp/*.cpp \
    && ctest --test-dir build --output-on-failure \
    && cmake -S . -B build-asan -G Ninja -DCMAKE_BUILD_TYPE=Debug -DSTYX_SANITIZE=ON \
    && cmake --build build-asan \
    && ASAN_OPTIONS=detect_leaks=0:exitcode=77 UBSAN_OPTIONS=halt_on_error=1:exitcode=78 \
         ctest --test-dir build-asan --output-on-failure \
    && cmake --install build --prefix /home/styx/dist --strip \
    && llvm-strip-18 --strip-unneeded /home/styx/dist/lib/libleanshared.so

FROM ${BASE_IMAGE} AS runtime
COPY --from=build /home/styx/dist /opt/styx
# Smoke-test the installed layout (RUNPATH, stripped libs) before shipping it.
RUN ["/opt/styx/bin/styx_m0"]
# Arbitrary unprivileged uid with no shell or home; the image holds nothing it can write to.
USER 65532:65532
ENTRYPOINT ["/opt/styx/bin/styx_m0"]
