cmake_minimum_required(VERSION 3.16)
project(ipc_chat LANGUAGES CXX)

set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/bin")

find_package(Threads REQUIRED)
find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Widgets)
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Widgets)
set(qt_widgets Qt${QT_VERSION_MAJOR}::Widgets)

file(GLOB common_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")
file(GLOB transport_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/conn_*.cpp")
list(REMOVE_ITEM common_sources ${transport_sources})

add_library(chat_common OBJECT ${common_sources})
target_include_directories(chat_common PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_compile_features(chat_common PUBLIC cxx_std_17)
target_compile_options(chat_common PUBLIC -Wall -Werror)
target_link_libraries(chat_common PUBLIC Threads::Threads ${qt_widgets})

foreach(transport IN LISTS transport_sources)
    get_filename_component(transport_name "${transport}" NAME_WE)
    string(REGEX REPLACE "^conn_" "" type_code "${transport_name}")
    add_executable(host_${type_code} "${transport}")
    target_link_libraries(host_${type_code} PRIVATE chat_common rt)
endforeach()

option(BUILD_TESTING "Build and register chat tests" OFF)
include(CTest)
if(BUILD_TESTING)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_test(NAME chat_integration
             COMMAND "${Python3_EXECUTABLE}" -B -m unittest discover
                     -s "${CMAKE_CURRENT_SOURCE_DIR}/tests" -v)
    set_tests_properties(chat_integration PROPERTIES TIMEOUT 120)

    add_executable(test_chat_window tests/test_chat_window.cpp src/chat_window.cpp)
    set_target_properties(test_chat_window PROPERTIES
                          RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
    target_include_directories(test_chat_window PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
    target_compile_features(test_chat_window PRIVATE cxx_std_17)
    target_compile_options(test_chat_window PRIVATE -Wall -Werror)
    target_link_libraries(test_chat_window PRIVATE ${qt_widgets})
    add_test(NAME chat_window COMMAND test_chat_window)
    set_tests_properties(chat_window PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 10)

    add_executable(test_chat_session tests/test_chat_session.cpp src/chat.cpp src/child.cpp
                    src/conn_sock.cpp src/message_sync.cpp src/protocol.cpp)
    set_target_properties(test_chat_session PROPERTIES
                          RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
    target_include_directories(test_chat_session PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
    target_compile_features(test_chat_session PRIVATE cxx_std_17)
    target_compile_options(test_chat_session PRIVATE -Wall -Werror)
    target_link_libraries(test_chat_session PRIVATE Threads::Threads rt)
    add_test(NAME chat_session COMMAND test_chat_session)
    set_tests_properties(chat_session PROPERTIES TIMEOUT 12)
endif()
