# Contributing to `amdoss`

Thanks for contributing to `amdoss`.

## Design Principles

1. **Zero heavyweight runtime dependencies.** Userspace libraries and the in-repo GPU/NPU compiler toolchains compile with a standard C11 compiler (`-Wall -Wextra -Wpedantic -Werror`) and no LLVM, ROCm, XRT, or MLIR-AIE installation.
2. **Honest hardware contracts.** Hardware tests exit with CTest's skip code (`77`) only when a required GPU/NPU device node is absent or inaccessible — never to hide malformed fixtures or real device failures.
3. **Clean kernel-driver hygiene.** Kernel module changes under `driver/` must build cleanly against upstream Linux kernel headers with zero new warnings and proper locking/lifetime management.

## Building & Testing

```sh
# Release (static)
cmake --preset release && cmake --build --preset release -j$(nproc)
ctest --test-dir build --output-on-failure -j4

# Shared libraries (for Python bindings)
cmake --preset shared && cmake --build --preset shared -j$(nproc)

# AddressSanitizer + UBSan
cmake --preset asan && cmake --build --preset asan -j$(nproc)
ctest --test-dir build-asan --output-on-failure -j4
```

## Commits & Versioning

- Follow [Conventional Commits](https://www.conventionalcommits.org/): `feat:`, `fix:`, `perf:`, `refactor:`, `docs:`, `test:`, `build:`, `ci:`, `chore:`.
- Keep one logical change per commit with an imperative subject line.
- Semantic Versioning (`vMAJOR.MINOR.PATCH`); update `CHANGELOG.md` on releases.
