#!/usr/bin/env bash
#
# Put the rocm dir wherever you want it then source this script to set the env
#
# 1. Dynamically determine the script's location (the ROCm root)

if [ "$#" -gt 0 ]; then
    if [ "$#" -lt 2 ]; then
        echo "Error: When providing arguments, both ROCM_PATH and ASIC are required."
        echo "Usage: source $0 <ROCM_PATH> <ASIC>"
        return 1 2>/dev/null || exit 1
    fi
    ROCM_PATH="$1"
    ASIC="$2"
else
    # 1. Dynamically determine the script's location (the ROCm root)
    if [ -n "${BASH_SOURCE[0]}" ]; then
        # Works when sourced in Bash
        ROCM_PATH="$(cd "$(dirname "${BASH_SOURCE[0]}")" >/dev/null 2>&1 && pwd)"
    else
        # Fallback
        ROCM_PATH="$(pwd)"
    fi

    ASIC="$(/opt/rocm/bin/rocm_agent_enumerator -name | grep -v -e '-generic' | sort -u | paste -sd ";" -)"
    if [[ -z "$ASIC" ]]; then
        ASIC="gfx1201"
    fi
fi

export ROCM_PATH

# paths

export GPU_ARCH="$ASIC"
export AMDGPU_TARGETS="$ASIC"
export ROCM_TARGETS="$ASIC"
export PYTORCH_ROCM_ARCH="$ASIC"
export CMAKE_HIP_ARCHITECTURES="$ASIC"
export ROCM_HOME=$ROCM_PATH
export HIP_ROOT_DIR="$ROCM_PATH"
export HIP_PATH="$ROCM_PATH"
export HSA_PATH="$ROCM_PATH"
export HIP_CLANG_PATH="$ROCM_PATH/llvm"
export HIP_INCLUDE_PATH="$ROCM_PATH/include"
export HIP_LIB_PATH="$ROCM_PATH/lib"
ROCM_SUBDIRS=$(find "$ROCM_PATH/lib/cmake" "-maxdepth" 1 "-mindepth" 1 "-type" d | paste "-sd" ":" -)
export CMAKE_PREFIX_PATH="$ROCM_PATH:$ROCM_PATH/lib/cmake:ROCM_SUBDIRS"
export CMAKE_MODULE_PATH="$CMAKE_PREFIX_PATH"
export HIP_DEVICE_LIB_PATH="/opt/rocm/amdgcn/bitcode/"
export PATH="$ROCM_PATH/../_rocm_sdk_core/bin:$ROCM_PATH/bin:$HIP_CLANG_PATH:$PATH"
HIP_SC=$(echo $HIP_CLANG_PATH/lib/clang/*/lib/linux)
export LD_LIBRARY_PATH=":$HIP_LIB_PATH:$ROCM_PATH/lib64:$ROCM_PATH/llvm/lib:$HIP_CLANG_PATH/lib/clang/*/lib/linux:/usr/lib:/usr/lib64"
export LIBRARY_PATH=":$HIP_LIB_PATH:$ROCM_PATH/lib64:/lib64:/lib:/usr/lib64/ffmpeg:/lib:/etc:/usr/lib:/usr/lib64" 
export CPATH="$HIP_INCLUDE_PATH:${CPATH:-}"
export PKG_CONFIG_PATH="$ROCM_PATH/lib/pkgconfig:${PKG_CONFIG_PATH:-}"



export HIP_COMPILER=clang
export CMAKE_HIP_COMPILER=$HIP_CLANG_PATH/bin/clang++
export CC=$HIP_CLANG_PATH/bin/clang
export CXX=$HIP_CLANG_PATH/bin/clang++

export MAKEFLAGS="-j64"
export HIP_PLATFORM=amd
export HIPFLAGS="--rocm-device-lib-path=$ROCM_PATH/amdgcn/bitcode"

# vision
export USE_WEBP=1
export USE_JPEG=1
export USE_PNG=1
export USE_HIP=1
export WITH_CUDA=1
export WITH_WEBP=1
export WITH_HIP=1
