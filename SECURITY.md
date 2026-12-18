# Security Policy

## Scope

`amdoss` interacts directly with Linux kernel accelerator interfaces (`/dev/dri/renderD*`, `/dev/kfd`, `/dev/accel/accel*`), parses ELF64 and MessagePack code objects, assembles GPU/NPU machine code, and includes optional out-of-tree Linux kernel modules under `driver/`.

Security-relevant issues include:

- Memory safety bugs (out-of-bounds reads/writes, integer overflows, use-after-free) in the assemblers, ELF/PDI/CDO parsers, or userspace runtime libraries
- Privilege escalation, ioctl validation flaws, or kernel crashes in `driver/amdxdna/` or `driver/amdoss_gpu/`
- Unintended cross-process memory exposure via DMA-BUF or KFD aperture handling

## Reporting a Vulnerability

Please do **not** report security vulnerabilities through public GitHub issues.

Use [GitHub Private Vulnerability Reporting](https://github.com/jdziat/amd-gpu-npu-oss/security/advisories/new) on this repository to submit a private advisory. Include:

1. Affected component (`libamdoss_*`, CLI tool, Python bindings, or `driver/*`)
2. Kernel version, GPU/NPU PCI ID, and commit SHA
3. Minimal reproduction steps or proof-of-concept input

## Response Expectations

- Initial acknowledgement within 72 hours
- Triage and remediation timeline once reproducible
- Coordinated disclosure with credit to the reporter upon fix release

## Supported Versions

Security fixes are applied to the `main` branch and the latest tagged release.
