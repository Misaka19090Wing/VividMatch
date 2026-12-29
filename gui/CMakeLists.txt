cmake_minimum_required(VERSION 3.16)
project(VividMatchGui VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/bin")

find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Widgets)
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Widgets)

if(DEFINED ENV{OpenCV_DIR} AND NOT DEFINED OpenCV_DIR)
    set(OpenCV_DIR "$ENV{OpenCV_DIR}")
endif()
find_package(OpenCV REQUIRED)

qt_add_executable(VividMatchGui WIN32
    src/main.cpp
    src/ui/main/mainwin.cpp
    src/ui/main/mainwin.h
    src/ui/main/applog.cpp
    src/ui/main/applog.h
    src/ui/main/comparisonlog.cpp
    src/ui/main/comparisonlog.h
    src/ui/main/comparisonnotifier.cpp
    src/ui/main/comparisonnotifier.h
    src/ui/main/imageio.h
    src/ui/main/pathmemory.h
    src/ui/main/keeppolicy.h
    src/ui/main/keeppolicydialog.cpp
    src/ui/main/keeppolicydialog.h
    src/ui/main/settingsdialog.cpp
    src/ui/main/settingsdialog.h
    src/ui/main/imagecomparepage.cpp
    src/ui/main/imagecomparepage.h
    src/ui/main/batchcompareworker.cpp
    src/ui/main/batchcompareworker.h
    src/ui/main/batchimagesettingsdialog.cpp
    src/ui/main/batchimagesettingsdialog.h
    src/ui/main/batchcomparepage.cpp
    src/ui/main/batchcomparepage.h
    src/ui/main/videocomparepage.cpp
    src/ui/main/videocomparepage.h
    src/ui/main/videobatchpage.cpp
    src/ui/main/videobatchpage.h
    src/ui/main/videobatchsettingsdialog.cpp
    src/ui/main/videobatchsettingsdialog.h
    src/ui/main/languagemanager.cpp
    src/ui/main/languagemanager.h
)

# The video pages fingerprint clips with the C++ video/audio headers, so they
# need OpenCV's include and library directories.
target_include_directories(VividMatchGui PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../cpp"
    ${OpenCV_INCLUDE_DIRS})
target_link_libraries(VividMatchGui PRIVATE Qt${QT_VERSION_MAJOR}::Widgets ${OpenCV_LIBS})

set_target_properties(VividMatchGui PROPERTIES
    WIN32_EXECUTABLE TRUE
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_SOURCE_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_SOURCE_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL "${CMAKE_SOURCE_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${CMAKE_SOURCE_DIR}/bin"
)

if(MSVC)
    target_compile_options(VividMatchGui PRIVATE /utf-8)
    target_compile_definitions(VividMatchGui PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()

# The compiled translations sit next to the executable so the portable package
# carries them. English is the source language, so only .qm files are needed;
# a missing one simply means the Chinese interface is not offered.
set(TRANSLATION_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../i18n")
file(GLOB TRANSLATION_FILES "${TRANSLATION_DIR}/*.qm")
if(TRANSLATION_FILES)
    add_custom_command(TARGET VividMatchGui POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory
                "$<TARGET_FILE_DIR:VividMatchGui>/translations"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${TRANSLATION_FILES}
                "$<TARGET_FILE_DIR:VividMatchGui>/translations"
        COMMENT "Copying translations next to the executable")
endif()
