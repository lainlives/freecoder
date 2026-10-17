# Find HIP/Rock compiler and libraries
find_program(HIPCC_EXECUTABLE NAMES hipcc hipcc-hiprocm HINTS ${HIP_ROOT_DIR}/llvm/bin ${HIP_ROOT_DIR}/bin PATH_SUFFIXES bin)

# Source roc_env.sh if found
find_program(ROC_ENV_SH HINTS ${HIP_ROOT_DIR}/hip/bin ${HIP_ROOT_DIR}/bin PATH_SUFFIXES hip/bin)
if(ROC_ENV_SH)
  # Log the path but don't auto-source (user should source manually or via script)
  message(STATUS "ROCm env script found at: ${ROC_ENV_SH}")
  message(STATUS "Run: source ${ROC_ENV_SH}")
endif()

mark_as_advanced(HIPCC_EXECUTABLE ROC_ENV_SH)

if(HIPCC_EXECUTABLE)
  message(STATUS "Found HIPCC compiler: ${HIPCC_EXECUTABLE}")
  set(HIP_FOUND TRUE)
  set(HIPCC_COMMAND "${HIPCC_EXECUTABLE}" CACHE FILEPATH "HIP compiler" FORCE)
else()
  message(FATAL_ERROR "hipcc not found. Install ROCm or set HIP_ROOT_DIR")
endif()
