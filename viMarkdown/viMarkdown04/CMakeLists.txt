cmake_minimum_required(VERSION 3.16)

add_compile_definitions(BUILD_WITH_CMAKE)

project(viMarkdown04 VERSION 0.4 LANGUAGES C CXX)

set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Widgets PrintSupport LinguistTools)
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Widgets PrintSupport LinguistTools)

add_subdirectory(../3rdparty/lunasvg lunasvg)
add_subdirectory(src)

if(WIN32)
    target_link_libraries(viMarkdown04 PRIVATE imm32)
endif()
