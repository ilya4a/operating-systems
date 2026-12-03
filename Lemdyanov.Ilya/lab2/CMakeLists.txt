cmake_minimum_required(VERSION 3.16)
project(ipc_chat LANGUAGES CXX)

set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/bin")

find_package(Threads REQUIRED)

file(GLOB common_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")
file(GLOB transport_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/conn_*.cpp")
list(REMOVE_ITEM common_sources ${transport_sources})

add_library(chat_common OBJECT ${common_sources})
target_compile_features(chat_common PUBLIC cxx_std_17)
target_compile_options(chat_common PUBLIC -Wall -Werror)
target_link_libraries(chat_common PUBLIC Threads::Threads)

foreach(transport IN LISTS transport_sources)
    get_filename_component(transport_name "${transport}" NAME_WE)
    string(REGEX REPLACE "^conn_" "" type_code "${transport_name}")
    add_executable(host_${type_code} "${transport}")
    target_link_libraries(host_${type_code} PRIVATE chat_common rt)
endforeach()
