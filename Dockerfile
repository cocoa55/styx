# syntax=docker/dockerfile:1

ARG BASE_IMAGE=ubuntu:24.04@sha256:168a88cc61bdd95c8f871e3903d4e0a525e340c2b28a70dadd6d1503ecc7c391

FROM ${BASE_IMAGE} AS toolchain

ARG LEAN_VERSION=4.36.0
ARG LEAN_SHA256=2b7ab1ed8b92d2e6abfaf41344823b510064dbc9c0260cac73eb496ab2dea6eb

RUN apt-get update && apt-get install -y --no-install-recommends \
      ca-certificates curl git zstd cmake ninja-build \
      clang-20 clang-tidy-20 lld-20 llvm-20 libclang-rt-20-dev \
      libc++-20-dev libc++abi-20-dev \
    && rm -rf /var/lib/apt/lists/*

RUN curl --proto '=https' --tlsv1.2 -fsSL -o /tmp/lean.tar.zst \
      "https://github.com/leanprover/lean4/releases/download/v${LEAN_VERSION}/lean-${LEAN_VERSION}-linux.tar.zst" \
    && echo "${LEAN_SHA256}  /tmp/lean.tar.zst" | sha256sum -c - \
    && mkdir -p /opt/lean \
    && tar --zstd -xf /tmp/lean.tar.zst -C /opt/lean --strip-components=1 --no-same-owner \
    && rm /tmp/lean.tar.zst \
    && /opt/lean/bin/lean --version

ENV PATH="/opt/lean/bin:${PATH}" CC=clang-20 CXX=clang++-20

RUN useradd --create-home --uid 10001 --shell /usr/sbin/nologin styx
USER styx
WORKDIR /home/styx/src

FROM toolchain AS source
ARG LEAN_VERSION
COPY --chown=styx:styx . .
RUN grep -qx "leanprover/lean4:v${LEAN_VERSION}" lean-toolchain \
      || { echo "Dockerfile LEAN_VERSION != lean-toolchain" >&2; exit 1; }

FROM source AS build
RUN cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
    && cmake --build build \
    && run-clang-tidy-20 -quiet -p build -j"$(nproc)" "$(pwd)/cpp/.*\.cpp" \
    && ctest --test-dir build --output-on-failure -j"$(nproc)" \
    && rm -rf build/m[0-9] build/upstream \
    && cmake --install build --prefix /home/styx/dist --strip \
    && llvm-strip-20 --strip-unneeded /home/styx/dist/lib/libleanshared.so

FROM source AS asan
RUN cmake -S . -B build-asan -G Ninja -DCMAKE_BUILD_TYPE=Debug -DSTYX_SANITIZE=ON \
    && cmake --build build-asan \
    && ASAN_OPTIONS=detect_leaks=0:exitcode=77 UBSAN_OPTIONS=halt_on_error=1:exitcode=78 \
         ctest --test-dir build-asan --output-on-failure -j"$(nproc)"

FROM toolchain AS cli
COPY --from=build --chown=styx:styx /home/styx/src /home/styx/src
WORKDIR /work
ENTRYPOINT ["/home/styx/src/build/styx"]

FROM ${BASE_IMAGE} AS runtime
COPY --from=build /home/styx/dist /opt/styx
RUN ["/opt/styx/bin/styx_m0"]
USER 65532:65532
ENTRYPOINT ["/opt/styx/bin/styx_m0"]
