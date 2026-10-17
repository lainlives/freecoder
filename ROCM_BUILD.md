# Building freecoder with ROCm/HIP Support

## Prerequisites

- ROCm 6.1 or 7.2 installed on system
- ROCm 6.1: `/opt/rocm`
- ROCm 7.2: `/opt/rocm-7.2.2`

## Build Scripts

### CPU-only Build (Default)
```bash
scripts/build.sh debug
scripts/build.sh release
```

### ROCm Build

**Using the dedicated ROCm build script:**

```bash
# For ROCm 6.1
scripts/build.sh release --rocm

# For ROCm 7.2
scripts/build_rocm.sh release
```

**Manual ROCm build with specific configurations:**

```bash
# Source ROCm environment
source /opt/rocm/rocm_env.sh  # ROCm 6.1
# or
export PATH="/opt/rocm-7.2.2/bin:/opt/rocm-7.2.2/llvm/bin:$PATH"
export HIP_ROOT_DIR="/opt/rocm-7.2.2"

# Configure
cmake -B build \
    -DCMAKE_BUILD_TYPE=Release \
    -DFREECODER_ENABLE_HIP=ON \
    -DCMAKE_C_COMPILER=/opt/rocm-7.2.2/llvm/bin/clang \
    -DCMAKE_CXX_COMPILER=/opt/rocm-7.2.2/llvm/bin/clang++

# Build
cmake --build build --parallel
```

## ROCm Environment Variables

The `build_rocm.sh` script automatically sets:

- `HIP_ROOT_DIR` - Path to ROCm installation (e.g., `/opt/rocm-7.2.2`)
- `HIP_PATH`, `HSA_PATH`, `ROCm_HOME` - ROCm installation path
- `HIP_CLANG_PATH` - LLVM installation path
- `HIP_INCLUDE_PATH`, `HIP_LIB_PATH` - Include and library paths
- `CMAKE_HIP_COMPILER` - AMDGPU clang compiler
- `CC`, `CXX` - C/C++ compilers (ROCm clang/clang++)
- `AMDGPU_TARGETS` - GPU architecture targets (e.g., `gfx900,xnack+,gfx906,xnack-,gfx90a,xnack-,gfx1030,xnack-,gfx1100,xnack+`)
- `CMAKE_HIP_ARCHITECTURES` - CMake HIP architecture specification

## Supported GPU Devices

The build supports these GPU architectures:

- **gfx900 (gfx90a)** - AMD Radeon RX Vega 56/64
- **gfx906** - AMD Instinct MI300 series
- **gfx90a (gfx94a)** - AMD Instinct MI200 series
- **gfx1030** - AMD Radeon RX 6000 series
- **gfx1100** - AMD Radeon RX 7000 series

## Running ROCm Builds

When building with ROCm, you must source the ROCm environment before running the binary (if not in the build script environment):

```bash
source /opt/rocm/rocm_env.sh
./build/release/out/bin/freecoder
```

Or set `LD_LIBRARY_PATH`:

```bash
export LD_LIBRARY_PATH=/opt/rocm-7.2.2/lib/x86_64:${LD_LIBRARY_PATH}
./build/release/out/bin/freecoder
```

## Troubleshooting

### HIPCC not found
Ensure ROCm is installed and `hipcc` is in your PATH:
```bash
which hipcc
```

### Build fails with HIP errors
- Verify ROCm installation: `hipcc --version`
- Check GPU availability: `rocm-smi` or `radeontop`
- Verify GPU architecture compatibility with your hipcc version

### Compiler mismatch
If `cmake` uses the wrong compiler, explicitly specify:
```bash
-cmake -B build \
    -DCMAKE_C_COMPILER=/opt/rocm-7.2.2/llvm/bin/clang \
    -DCMAKE_CXX_COMPILER=/opt/rocm-7.2.2/llvm/bin/clang++
```

## CMake FindHIP Implementation

The `cmake/FindHIP.cmake` module:

1. **Detects HIPCC compiler** using `find_program()`:
   - Searches first in `${HIP_ROOT_DIR}/llvm/bin`
   - Then in `${HIP_ROOT_DIR}/bin`
   - Accepts `hipcc` or `hipcc-hiprocm`

2. **Reports ROCm environment script location** if found:
   - Searches `${HIP_ROOT_DIR}/hip/bin`
   - Provides guidance to source it manually

3. **Sets HIP_FOUND** to indicate successful discovery

4. **Sets HIPCC_COMMAND** cache variable for use in downstream builds

## Differences from Standard CPU Build

| Aspect | CPU Build | ROCm Build |
|--------|-----------|------------|
| HIP option | OFF | ON |
| Compiler | GCC/Clang | ROCm Clang |
| GPU support | None | AMD GPU kernels |
| llama.cpp | CPU backends | CPU + GPU backends |
| Link libraries | Standard | HIP runtime + ROCm libraries |
| GPU arch flags | `-march=native` | `AMDGPU_TARGETS` |
