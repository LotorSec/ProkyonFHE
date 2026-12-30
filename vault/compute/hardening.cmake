# Applies to our Linux targets, including a separately built CPU or CUDA worker.
# The packaged FUSE helper and prebuilt libraries retain their own build flags.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID MATCHES "^(GNU|Clang)$")
  set(CMAKE_POSITION_INDEPENDENT_CODE ON)
  add_link_options(-pie "LINKER:-z,relro,-z,now,-z,noexecstack")
  if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 14)
    add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:-fhardened>")
  else()
    add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:-fstack-protector-strong;-D_GLIBCXX_ASSERTIONS>"
                        "$<$<AND:$<COMPILE_LANGUAGE:CXX>,$<CONFIG:Release>>:-D_FORTIFY_SOURCE=2>")
  endif()
  add_compile_options("$<$<COMPILE_LANG_AND_ID:CUDA,NVIDIA>:-Xcompiler=-fstack-protector-strong>")
endif()
