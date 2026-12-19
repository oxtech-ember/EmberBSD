# Intel NPU firmware interface headers

These two headers describe the binary interface of the Intel NPU firmware.
Both have the MIT license. Do not edit them. Import a new version as a whole file.

| File | Origin | Interface version | SHA-256 |
|---|---|---|---|
| `include/vpu_boot_api.h` | Linux v6.18, `drivers/accel/ivpu/vpu_boot_api.h` | Boot API 3.28 | `cd965089eb21d8dccfe803e52a56fdf02a6957f66d966ff8d36c17c6baaa2e93` |
| `include/vpu_jsm_api.h` | [intel/linux-npu-driver](https://github.com/intel/linux-npu-driver) `ad10c532ab07` (v1.39.1) | JSM API 3.43 | `0949e55e88c68e80accee15a596b13b26d89dee0b529c9136033ca506e0aede8` |

The firmware image itself is not in this tree. See `sys/dev/pci/ivpu/README.md`.
