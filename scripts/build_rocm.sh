#!/usr/bin/env bash
#
# Configure and build freecoder with ROCm/HIP support.
#
# Usage: scripts/build_rocm.sh [preset] [--clean]
#   preset   one of: debug (default), release, asan
#   --clean  remove the build directory first
#

set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$repo_root"

preset="debug"
clean=0
for arg in "$@"; do
  case "$arg" in
    --clean) clean=1 ;;
    debug|release|asan) preset="$arg" ;;
    *) echo "unknown argument: $arg" >&2; exit 2 ;;
  esac
done

if [[ "$clean" -eq 1 ]]; then
  echo "Removing build directory for preset '$preset'..."
  rm -rf "$repo_root/build/${preset}"
  [[ "$preset" == "debug" ]] && rm -rf "$repo_root/build"
fi

# Set ROCm environment variables
echo "Setting up ROCm environment..."
export ROCM_HOME=/home/lainlives/opt/rocm-7.2.2
export HIP_ROOT_DIR=${ROCM_HOME}
export HIP_PATH=${ROCM_HOME}
export HSA_PATH=${ROCM_HOME}
export HIP_CLANG_PATH=${ROCM_HOME}/llvm
export HIP_INCLUDE_PATH=${ROCM_HOME}/include
export HIP_LIB_PATH=${ROCM_HOME}/lib
export HIP_COMPILER=clang
export CMAKE_HIP_COMPILER=${ROCM_HOME}/amdclang++
export CC=${ROCM_HOME}/llvm/bin/clang
export CXX=${ROCM_HOME}/llvm/bin/clang++
export HIPCC=${ROCM_HOME}/bin/hipcc

# GPU architecture and targets
export GPU_ARCH=gfx1202
export AMDGPU_TARGETS=gfx900:xnack+,gfx906:xnack-,gfx90a:xnack-,gfx1030:xnack-,gfx1100:xnack+
export CMAKE_HIP_ARCHITECTURES="gfx900:xnack-,gfx906:xnack-,gfx90a:xnack-,gfx1030:xnack-,gfx1100:xnack-"
export CMAKE_ROCm_ARCH=$AMDGPU_TARGETS

export ROCM_HOME/lib64:/usr/lib64:/lib64
export LD_LIBRARY_PATH=${ROCM_HOME}/lib:${LD_LIBRARY_PATH}
export PATH=${ROCM_HOME}/bin:${ROCM_HOME}/llvm/bin:${PATH}

# Build with HIP compiler
echo "Configuring with ROCm/HIP support..."
cmake -B "$repo_root/build/${preset}" \
    -DCMAKE_BUILD_TYPE="${preset}" \
    -DFREECODER_ENABLE_HIP=ON \
    -DCMAKE_C_COMPILER=${CC} \
    -DCMAKE_CXX_COMPILER=${CXX} \
    -DCMAKE_HIP_COMPILER=${CMAKE_HIP_COMPILER} \
    -DAMDGPU_TARGETS=${AMDGPU_TARGETS}

echo "Building preset '$preset' with ROCm..."
cmake --build "$repo_root/build/${preset}" --parallel

echo "Done. Binaries are in $repo_root/build/${preset}/out/bin"
echo "Note: For ROCm builds, you must source roc_env.sh before running the binary:"
echo "  source /opt/rocm/rocm_env.sh"
