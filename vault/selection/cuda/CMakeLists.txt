# Private selector evaluator. Embed the exact checked module, so the worker
# never looks for a loose cubin in the launcher's working directory.
find_package(CUDAToolkit REQUIRED)
set(pg7_targets)
if(NOT CMAKE_CUDA_ARCHITECTURES)
  set(CMAKE_CUDA_ARCHITECTURES 86)
endif()
foreach(arch IN LISTS CMAKE_CUDA_ARCHITECTURES)
  if(arch MATCHES "^([0-9]+)(-real|-virtual)?$")
    set(sm "${CMAKE_MATCH_1}")
    list(APPEND pg7_targets "--generate-code=arch=compute_${sm},code=sm_${sm}")
  elseif(arch STREQUAL "native")
    list(APPEND pg7_targets "-arch=native")
  else()
    message(FATAL_ERROR "Use numeric CUDA architectures or native for the BGV selector")
  endif()
endforeach()
list(REMOVE_DUPLICATES pg7_targets)
set(image "${CMAKE_CURRENT_BINARY_DIR}/pg7.fatbin")
set(header "${CMAKE_CURRENT_BINARY_DIR}/pg7_image.inc")
add_custom_command(OUTPUT "${header}"
  COMMAND "${CUDAToolkit_NVCC_EXECUTABLE}" --fatbin -std=c++17 -O3 ${pg7_targets}
          "${CMAKE_CURRENT_SOURCE_DIR}/pg7.cu" -o "${image}"
  COMMAND "${CMAKE_COMMAND}" "-DIMAGE=${image}" "-DHEADER=${header}" -P "${CMAKE_CURRENT_SOURCE_DIR}/embed.cmake"
  DEPENDS pg7.cu embed.cmake CMakeLists.txt
  BYPRODUCTS "${image}" VERBATIM)
add_library(selection_cuda STATIC driver.cpp "${header}")
target_compile_definitions(selection_cuda PUBLIC PROKYON_SELECTION_CUDA=1)
target_compile_options(selection_cuda PRIVATE -Wall -Wextra -Wpedantic)
target_include_directories(selection_cuda PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_include_directories(selection_cuda SYSTEM PRIVATE "${CUDAToolkit_INCLUDE_DIRS}")
target_link_libraries(selection_cuda PRIVATE ${CMAKE_DL_LIBS})
