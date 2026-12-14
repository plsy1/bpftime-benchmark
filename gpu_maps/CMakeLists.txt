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
