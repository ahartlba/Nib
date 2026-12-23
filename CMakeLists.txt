cmake_minimum_required(VERSION 3.24)
project(Nib VERSION 0.1.0 LANGUAGES CXX)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_OSX_DEPLOYMENT_TARGET 14.0 CACHE STRING "")
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
add_compile_options(-Wall -Wextra -Wno-missing-field-initializers -Wno-unused-parameter)
option(NIB_SANITIZE "Build with address and undefined behaviour sanitizers" OFF)
if(NIB_SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
endif()

if(APPLE)
  enable_language(OBJCXX)
  set(NIB_SYSTEM src/posix/process.cpp src/posix/system.cpp src/posix/terminal.cpp)
else()
  message(FATAL_ERROR "Nib runs on macOS only so far. docs/porting.md says what another system needs.")
endif()

add_library(nibcore STATIC ${NIB_SYSTEM}
  src/core/config.cpp src/core/document.cpp src/core/editor.cpp src/core/git.cpp src/core/grid.cpp src/core/json.cpp
  src/core/lisplint.cpp src/core/lsp.cpp src/core/project.cpp src/core/python.cpp
  src/core/syntax.cpp src/core/terminal.cpp src/core/texlint.cpp src/core/texpreview.cpp src/core/text.cpp)
target_include_directories(nibcore PUBLIC src/core)

enable_testing()
add_executable(nib_tests tests/core_tests.cpp)
target_link_libraries(nib_tests nibcore)
target_compile_definitions(nib_tests PRIVATE RES="${CMAKE_SOURCE_DIR}/resources")
foreach(group unit git shell lisp tex clangd pyright-langserver ruff)
  add_test(NAME ${group} COMMAND nib_tests ${group})
endforeach()

set(NIB_UI src/ui/app.cpp src/ui/git.cpp src/ui/lang.cpp src/ui/picture.cpp src/ui/scm.cpp src/ui/view.cpp)

# The window. Another system adds its own block here.
add_executable(Nib MACOSX_BUNDLE src/mac/main.mm src/mac/renderer.mm ${NIB_UI})
target_compile_options(Nib PRIVATE $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
target_link_libraries(Nib PRIVATE nibcore "-framework AppKit" "-framework Metal" "-framework QuartzCore"
  "-framework CoreText" "-framework ImageIO" "-framework UniformTypeIdentifiers" "-framework Carbon")
set_target_properties(Nib PROPERTIES MACOSX_BUNDLE_INFO_PLIST ${CMAKE_SOURCE_DIR}/src/mac/Info.plist.in)
add_custom_command(TARGET Nib POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/resources $<TARGET_BUNDLE_CONTENT_DIR:Nib>/Resources
  COMMAND codesign --force --sign - $<TARGET_BUNDLE_DIR:Nib>
  COMMENT "Bundling fonts and signing")

find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
  add_test(NAME portable COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/portable.py)
  add_test(NAME ui COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/ui_tests.py $<TARGET_FILE:Nib>)
endif()
