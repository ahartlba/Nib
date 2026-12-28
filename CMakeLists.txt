cmake_minimum_required(VERSION 3.24)
project(Nib VERSION 0.1.0 LANGUAGES C CXX)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_OSX_DEPLOYMENT_TARGET 14.0 CACHE STRING "")
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(MSVC)
  add_compile_options(/utf-8 /permissive- /EHsc /MP)
  add_compile_definitions(UNICODE _UNICODE NOMINMAX _CRT_SECURE_NO_WARNINGS _WIN32_WINNT=0x0A00 NTDDI_VERSION=0x0A000006)
  set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreaded)  # nothing else to install
else()
  add_compile_options(-Wall -Wextra -Wno-missing-field-initializers -Wno-unused-parameter)
endif()
configure_file(src/version.h.in ${CMAKE_BINARY_DIR}/generated/nib_version.h @ONLY)
option(NIB_SANITIZE "Build with address and undefined behaviour sanitizers" OFF)
if(NIB_SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
endif()

if(APPLE)
  enable_language(OBJCXX)
  set(NIB_SYSTEM src/posix/process.cpp src/posix/system.cpp src/posix/terminal.cpp)
elseif(WIN32)
  enable_language(RC)
  set(NIB_SYSTEM src/win/process.cpp src/win/system.cpp src/win/terminal.cpp)
else()
  message(FATAL_ERROR "Nib runs on macOS and Windows only so far. docs/porting.md says what another system needs.")
endif()

add_library(nibcore STATIC ${NIB_SYSTEM}
  src/core/commands.cpp src/core/config.cpp src/core/document.cpp src/core/editor.cpp src/core/git.cpp src/core/grid.cpp src/core/inbox.cpp src/core/json.cpp
  src/core/lisplint.cpp src/core/lsp.cpp src/core/notebook.cpp src/core/project.cpp src/core/python.cpp
  src/core/formula.cpp src/core/syntax.cpp src/core/terminal.cpp src/core/texlint.cpp src/core/texpreview.cpp src/core/text.cpp)
target_include_directories(nibcore PUBLIC src/core)
if(WIN32)
  target_link_libraries(nibcore PUBLIC ole32 shell32 user32 advapi32)
endif()

enable_testing()
add_executable(nib_tests tests/core_tests.cpp)
target_link_libraries(nib_tests nibcore)
target_compile_definitions(nib_tests PRIVATE RES="${CMAKE_SOURCE_DIR}/resources")
set(NIB_TESTS unit git shell tex formulas clangd pyright-langserver ruff)
if(APPLE)
  list(APPEND NIB_TESTS lisp)
endif()
foreach(group ${NIB_TESTS})
  add_test(NAME ${group} COMMAND nib_tests ${group})
endforeach()

set(NIB_UI src/ui/app.cpp src/ui/git.cpp src/ui/kernel.cpp src/ui/lang.cpp src/ui/notebook.cpp src/ui/picture.cpp src/ui/scm.cpp src/ui/script.cpp src/ui/slash.cpp src/ui/view.cpp)

# The nib command, inside of the app
add_executable(nibcli src/cli/main.cpp)
target_include_directories(nibcli PRIVATE ${CMAKE_BINARY_DIR}/generated)
target_link_libraries(nibcli PRIVATE nibcore)
set_target_properties(nibcli PROPERTIES OUTPUT_NAME nib RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/cli)
if(WIN32)
  set_target_properties(nibcli PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/Nib/bin RUNTIME_OUTPUT_DIRECTORY_RELEASE ${CMAKE_BINARY_DIR}/Nib/bin)
endif()

# The window. Another system adds its own block here.
if(APPLE)
  add_executable(Nib MACOSX_BUNDLE src/mac/main.mm src/mac/renderer.mm ${NIB_UI})
  target_include_directories(Nib PRIVATE ${CMAKE_BINARY_DIR}/generated)
  target_compile_options(Nib PRIVATE $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
  target_link_libraries(Nib PRIVATE nibcore "-framework AppKit" "-framework Metal" "-framework QuartzCore"
    "-framework CoreText" "-framework ImageIO" "-framework UniformTypeIdentifiers" "-framework Carbon")
  # A new nib command is bundled and signed too, which happens after linking
  set_target_properties(Nib PROPERTIES MACOSX_BUNDLE_INFO_PLIST ${CMAKE_SOURCE_DIR}/src/mac/Info.plist.in LINK_DEPENDS $<TARGET_FILE:nibcli>)
  add_custom_command(TARGET Nib POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/resources $<TARGET_BUNDLE_CONTENT_DIR:Nib>/Resources
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_SOURCE_DIR}/LICENSE $<TARGET_BUNDLE_CONTENT_DIR:Nib>/Resources/LICENSE.txt
    COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_BUNDLE_CONTENT_DIR:Nib>/Helpers
    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:nibcli> $<TARGET_BUNDLE_CONTENT_DIR:Nib>/Helpers/nib
    COMMAND codesign --force --sign - $<TARGET_BUNDLE_CONTENT_DIR:Nib>/Helpers/nib
    COMMAND codesign --force --sign - $<TARGET_BUNDLE_DIR:Nib>
    COMMENT "Bundling fonts and signing")
else()
  # Draws SVGs, which Windows cannot do by itself. This commit is the first that can be kept from opening files.
  include(FetchContent)
  set(LUNASVG_DISABLE_EXTERNAL_RESOURCES ON CACHE BOOL "" FORCE)
  set(LUNASVG_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
  set(BUILD_SHARED_LIBS OFF)
  FetchContent_Declare(lunasvg GIT_REPOSITORY https://github.com/sammycage/lunasvg.git GIT_TAG 470e78e2953dcf0d4b46322d64eed6ca84156fec)
  FetchContent_MakeAvailable(lunasvg)
  add_executable(Nib WIN32 src/win/main.cpp src/win/pictures.cpp src/win/renderer.cpp src/win/Nib.rc src/win/Nib.manifest ${NIB_UI})
  target_include_directories(Nib PRIVATE ${CMAKE_BINARY_DIR}/generated)
  target_link_libraries(Nib PRIVATE nibcore lunasvg::lunasvg d3d11 dxgi d3dcompiler dwrite windowscodecs dwmapi comctl32 dbghelp imm32 propsys uuid gdi32 advapi32)
  if(MSVC)  # names for crash reports, kept beside the build and not in the download
    target_compile_options(Nib PRIVATE /Zi)
    target_link_options(Nib PRIVATE /DEBUG /OPT:REF /OPT:ICF /INCREMENTAL:NO)
    set_target_properties(Nib PROPERTIES PDB_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR} PDB_OUTPUT_DIRECTORY_RELEASE ${CMAKE_BINARY_DIR})
  endif()
  set_target_properties(Nib PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/Nib RUNTIME_OUTPUT_DIRECTORY_RELEASE ${CMAKE_BINARY_DIR}/Nib)
  add_custom_command(TARGET Nib POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/resources $<TARGET_FILE_DIR:Nib>/resources
    COMMAND ${CMAKE_COMMAND} -E rm -f $<TARGET_FILE_DIR:Nib>/resources/Nib.icns
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_SOURCE_DIR}/LICENSE $<TARGET_FILE_DIR:Nib>/LICENSE.txt
    COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:Nib>/resources/licenses
    COMMAND ${CMAKE_COMMAND} -E copy ${lunasvg_SOURCE_DIR}/LICENSE $<TARGET_FILE_DIR:Nib>/resources/licenses/lunasvg.txt
    COMMAND ${CMAKE_COMMAND} -E copy ${lunasvg_SOURCE_DIR}/plutovg/LICENSE $<TARGET_FILE_DIR:Nib>/resources/licenses/plutovg.txt
    COMMAND ${CMAKE_COMMAND} -E copy ${lunasvg_SOURCE_DIR}/plutovg/source/FTL.TXT $<TARGET_FILE_DIR:Nib>/resources/licenses/freetype.txt
    COMMENT "Copying fonts and licences")
endif()

add_dependencies(Nib nibcli)

find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
  add_test(NAME portable COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/portable.py)
  add_test(NAME ui COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/ui_tests.py $<TARGET_FILE:Nib>)
endif()
