# The GPU map model as a layer of its own (plan gpu/extract-plan-20261214).
# layout: the device layouts and the device functions' PTX (std only).
# emit: the PTX emitters; it sees only the layer's own directories, never a
# bpftime one, so a host other than bpftime can build and call it.
add_library(gpu_maps_layout INTERFACE)
target_include_directories(gpu_maps_layout INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/layout)

add_library(gpu_maps_emit STATIC emit/gpu_maps_emit.cpp)
set_target_properties(gpu_maps_emit PROPERTIES POSITION_INDEPENDENT_CODE ON CXX_STANDARD 20)
target_include_directories(gpu_maps_emit PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/emit)
target_link_libraries(gpu_maps_emit PUBLIC gpu_maps_layout)

# store: the record stream's area and its operations, and the host interface
# (no CUDA: the syscall server uses it). deliver: the record stream's delivery
# (CUDA driver API). Both see only gpu_maps/ and CUDA's headers (plan step X2).
if(BPFTIME_ENABLE_CUDA_ATTACH)
  include(${CMAKE_SOURCE_DIR}/cmake/cuda.cmake)
  find_cuda()
  add_library(gpu_maps_store STATIC host/gpu_maps_host.cpp store/recstream_store.cpp store/hash_store.cpp)
  set_target_properties(gpu_maps_store PROPERTIES POSITION_INDEPENDENT_CODE ON CXX_STANDARD 20)
  target_include_directories(gpu_maps_store PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/host ${CMAKE_CURRENT_SOURCE_DIR}/store)
  target_link_libraries(gpu_maps_store PUBLIC gpu_maps_layout)

  add_library(gpu_maps_deliver STATIC deliver/recstream_deliver.cpp deliver/model_deliver.cpp)
  set_target_properties(gpu_maps_deliver PROPERTIES POSITION_INDEPENDENT_CODE ON CXX_STANDARD 20)
  target_include_directories(gpu_maps_deliver PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/deliver ${CUDA_INCLUDE_PATH})
  target_link_libraries(gpu_maps_deliver PUBLIC gpu_maps_store)
endif()

# The C interface for hosts other than bpftime (plan step X3): the emitter
# alone (no CUDA) and the record stream in a host's process.
if(BPFTIME_ENABLE_CUDA_ATTACH)
  add_library(gpu_maps_emit_c SHARED capi/gpu_maps_emit_c.cpp)
  set_target_properties(gpu_maps_emit_c PROPERTIES CXX_STANDARD 20)
  target_include_directories(gpu_maps_emit_c PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/capi)
  target_link_libraries(gpu_maps_emit_c PRIVATE gpu_maps_emit)

  add_library(gpu_maps_stream_c SHARED capi/gpu_maps_stream_c.cpp)
  set_target_properties(gpu_maps_stream_c PROPERTIES CXX_STANDARD 20)
  target_include_directories(gpu_maps_stream_c PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/capi)
  target_link_directories(gpu_maps_stream_c PRIVATE ${CUDA_LIBRARY_PATH})
  target_link_libraries(gpu_maps_stream_c PRIVATE gpu_maps_deliver cuda)
endif()
