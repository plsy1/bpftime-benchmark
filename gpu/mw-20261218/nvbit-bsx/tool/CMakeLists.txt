include(${CMAKE_CURRENT_SOURCE_DIR}/../gm_common/gm_tool.cmake)
gm_nvbit_tool(bsx)
nvbit_add_tool_kernel(bsx
  SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/tool_func/flush_channel.cu"
  MAIN_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/bsx.cu"
  BIN2C_NAME flush_channel_bin
)
