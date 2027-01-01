cmake_minimum_required(VERSION 3.16)

project(vivi VERSION 0.0.1 LANGUAGES CXX)

set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Widgets)
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Widgets)

set(PROJECT_SOURCES
    src/main.cpp
    src/MainWindow.cpp
    src/MainWindow.h
    src/MainWindow.ui
    src/VTextEdit.cpp
    src/VTextEdit.h
    src/diff.cpp
    src/diff.h
    src/ver.h
    ../src/TextEdit.cpp
    ../src/TextEdit.h
    ../src/TextDocument.cpp
    ../src/TextDocument.h
    ../src/TextCursor.h
    ../src/UndoMgr.cpp
    ../src/UndoMgr.h
    ../src/ViEngine.cpp
    ../src/ViEngine.h
    ../src/gap_buffer.h
    ../src/LineBlock.h
    ../src/LineMgr.h
    ../src/ViewLineBlock.h
    ../src/ViewLineMgr.h
)

if(${QT_VERSION_MAJOR} GREATER_EQUAL 6)
    qt_add_executable(vivi
        MANUAL_FINALIZATION
        ${PROJECT_SOURCES}
        src/MainWindow.qrc
    )
else()
    add_executable(vivi
        ${PROJECT_SOURCES}
        src/MainWindow.qrc
    )
endif()

target_include_directories(vivi PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/../src"
)

target_compile_definitions(vivi PRIVATE
    NOMINMAX
    _CRT_SECURE_NO_WARNINGS
)

if(MSVC)
    target_compile_options(vivi PRIVATE /utf-8 /EHsc)
endif()

target_link_libraries(vivi PRIVATE
    Qt${QT_VERSION_MAJOR}::Widgets
)

if(WIN32)
    target_link_libraries(vivi PRIVATE
        imm32
        ole32
        shell32
    )
endif()

if(${QT_VERSION} VERSION_LESS 6.1.0)
    set(BUNDLE_ID_OPTION MACOSX_BUNDLE_GUI_IDENTIFIER com.example.vivi)
endif()
set_target_properties(vivi PROPERTIES
    ${BUNDLE_ID_OPTION}
    MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION}
    MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}
    MACOSX_BUNDLE TRUE
    WIN32_EXECUTABLE TRUE
)

include(GNUInstallDirs)
install(TARGETS vivi
    BUNDLE DESTINATION .
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

if(QT_VERSION_MAJOR EQUAL 6)
    qt_finalize_executable(vivi)
endif()
