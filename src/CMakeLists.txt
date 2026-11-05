cmake_minimum_required(VERSION 3.16)
project(whisper-hotkeyd VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Widgets)
find_package(KF6GlobalAccel REQUIRED)
find_package(whisper CONFIG REQUIRED)
include(CTest)

add_executable(whisper-hotkeyd whisper-hotkeyd.cpp recognizer-worker.cpp recognizer-service.cpp resource-monitor.cpp audio-file-preparation.cpp)

target_compile_options(whisper-hotkeyd PRIVATE -Wall -Wextra)
target_link_libraries(whisper-hotkeyd PRIVATE Qt6::Widgets KF6::GlobalAccel whisper)

if(BUILD_TESTING)
    add_executable(recognizer-session-test tests/recognizer-session-test.cpp recognizer-service.cpp)
    target_include_directories(recognizer-session-test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(recognizer-session-test PRIVATE Qt6::Widgets)
    add_test(NAME recognizer-session COMMAND recognizer-session-test)
    set_tests_properties(recognizer-session PROPERTIES TIMEOUT 20)
    add_executable(audio-preparation-test tests/audio-preparation-test.cpp audio-file-preparation.cpp)
    target_include_directories(audio-preparation-test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(audio-preparation-test PRIVATE Qt6::Widgets)
    add_test(NAME audio-preparation COMMAND audio-preparation-test)
    set_tests_properties(audio-preparation PROPERTIES TIMEOUT 25)
endif()

install(TARGETS whisper-hotkeyd RUNTIME DESTINATION bin)
install(FILES whisper-hotkeyd.desktop DESTINATION share/applications)
