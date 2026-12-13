FROM ubuntu:24.04

RUN apt-get update && apt-get install -y --no-install-recommends \
    ca-certificates curl git build-essential \
    clang-18 clang-tidy-18 lld-18 llvm-18 \
    && rm -rf /var/lib/apt/lists/*

ENV CC=clang-18 CXX=clang++-18
ENV PATH="/root/.elan/bin:${PATH}"

RUN curl https://elan.lean-lang.org/elan-init.sh -sSf | sh -s -- -y --default-toolchain leanprover/lean4:v4.14.0

WORKDIR /workspace
