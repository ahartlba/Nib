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

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  set(LINUX ON)
endif()
if(APPLE OR LINUX)
  set(NIB_SYSTEM src/posix/process.cpp src/posix/system.cpp src/posix/terminal.cpp)
endif()
if(APPLE)
  enable_language(OBJCXX)
elseif(WIN32)
  enable_language(RC)
  set(NIB_SYSTEM src/win/process.cpp src/win/system.cpp src/win/terminal.cpp)
elseif(NOT LINUX)
  message(FATAL_ERROR "Nib runs on macOS, Windows and Linux only so far. docs/porting.md says what another system needs.")
endif()

add_library(nibcore STATIC ${NIB_SYSTEM}
  src/core/commands.cpp src/core/config.cpp src/core/document.cpp src/core/editor.cpp src/core/git.cpp src/core/graph.cpp src/core/grid.cpp src/core/inbox.cpp src/core/json.cpp
  src/core/lisplint.cpp src/core/lsp.cpp src/core/notebook.cpp src/core/fold.cpp src/core/page.cpp src/core/plugins.cpp src/core/project.cpp src/core/python.cpp
  src/core/formula.cpp src/core/syntax.cpp src/core/terminal.cpp src/core/snippet.cpp src/core/texlint.cpp src/core/texpreview.cpp src/core/text.cpp src/core/wasm.cpp src/core/unsaved.cpp src/core/wrap.cpp
  src/plugins/bookmarks.c src/plugins/editorconfig.c src/plugins/todo.c src/plugins/git.cpp src/plugins/vim.cpp src/plugins/markdown.cpp src/plugins/tests.cpp src/plugins/debug.cpp)
target_include_directories(nibcore PUBLIC src/core)
if(WIN32)
  target_link_libraries(nibcore PUBLIC ole32 shell32 user32 advapi32)
elseif(LINUX)
  find_package(Threads REQUIRED)
  target_link_libraries(nibcore PUBLIC Threads::Threads ${CMAKE_DL_LIBS} util)
endif()

# Runs plugins from others. A ready-made library, loaded only when such a plugin is turned on.
option(NIB_WASM "Support plugins from others, with Wasmtime (downloaded)" ON)
if(NIB_WASM)
  include(FetchContent)
  set(WASMTIME_VERSION v52.0.1)
  set(WASMTIME_SHA_aarch64-macos.tar.xz 225fea0c00601820a3e6a61a6cc1ad7556c48c4aaab18058901470aaf2524fbf)
  set(WASMTIME_SHA_x86_64-macos.tar.xz e62ccab87aa7276cb3acd9e295fb00eee9e29ad1f4f53e1d117af6a6f47e3e89)
  set(WASMTIME_SHA_aarch64-linux.tar.xz 5d4362d027f65428c39c2b79fd1f59c757770efdff33dacd6e419c56efad6bc3)
  set(WASMTIME_SHA_x86_64-linux.tar.xz a700878350b2bd6ac51396504acb7c5ef89817dd8e72f9e8a7be5888396c65e2)
  set(WASMTIME_SHA_x86_64-windows.zip 18fea985003c81a45cbd63d705d0009f53ec01675dce560dc8701db0ff020c02)
  if(WIN32)
    set(WASMTIME_BUILDS x86_64-windows.zip)
  elseif(LINUX)
    set(WASMTIME_BUILDS ${CMAKE_SYSTEM_PROCESSOR}-linux.tar.xz)
  else()
    set(archs ${CMAKE_OSX_ARCHITECTURES})
    if(NOT archs)
      set(archs ${CMAKE_SYSTEM_PROCESSOR})
    endif()
    list(TRANSFORM archs REPLACE "arm64" "aarch64")
    list(TRANSFORM archs APPEND "-macos.tar.xz" OUTPUT_VARIABLE WASMTIME_BUILDS)
  endif()
  foreach(b ${WASMTIME_BUILDS})
    string(REGEX REPLACE "^([a-z0-9_]+-[a-z]+)[.](.+)$" "wasmtime-${WASMTIME_VERSION}-\\1-c-api.\\2" file ${b})
    string(MAKE_C_IDENTIFIER "wasmtime_${b}" name)
    FetchContent_Declare(${name} URL https://github.com/bytecodealliance/wasmtime/releases/download/${WASMTIME_VERSION}/${file} URL_HASH SHA256=${WASMTIME_SHA_${b}} DOWNLOAD_EXTRACT_TIMESTAMP ON)
    FetchContent_MakeAvailable(${name})
    set(WASMTIME_DIR ${${name}_SOURCE_DIR})
    list(APPEND WASMTIME_LIBS ${WASMTIME_DIR}/lib/libwasmtime.dylib)
  endforeach()
  if(WIN32)
    set(WASMTIME_LIB ${WASMTIME_DIR}/lib/wasmtime.dll)
  elseif(LINUX)
    set(WASMTIME_LIB ${CMAKE_BINARY_DIR}/libwasmtime.so)
    add_custom_command(OUTPUT ${WASMTIME_LIB} DEPENDS ${WASMTIME_DIR}/lib/libwasmtime.so VERBATIM COMMAND ${CMAKE_STRIP} --strip-unneeded -o ${WASMTIME_LIB} ${WASMTIME_DIR}/lib/libwasmtime.so)
  else()
    set(WASMTIME_LIB ${CMAKE_BINARY_DIR}/libwasmtime.dylib)
    add_custom_command(OUTPUT ${WASMTIME_LIB} DEPENDS ${WASMTIME_LIBS} VERBATIM
      COMMAND lipo -create ${WASMTIME_LIBS} -output ${WASMTIME_LIB}
      COMMAND strip -x -no_code_signature_warning ${WASMTIME_LIB}
      COMMAND codesign --force --sign - ${WASMTIME_LIB}
      COMMENT "Preparing Wasmtime")
  endif()
  add_custom_target(wasmtime_library DEPENDS ${WASMTIME_LIB})
  target_compile_definitions(nibcore PRIVATE NIB_WASM)
  target_include_directories(nibcore SYSTEM PRIVATE ${WASMTIME_DIR}/include)
  add_dependencies(nibcore wasmtime_library)
endif()

enable_testing()
add_executable(nib_tests tests/core_tests.cpp)
target_link_libraries(nib_tests nibcore)
target_compile_definitions(nib_tests PRIVATE RES="${CMAKE_SOURCE_DIR}/resources" GUESTS="${CMAKE_SOURCE_DIR}/tests/guest" WASMTIME="${WASMTIME_LIB}")
set(NIB_TESTS unit git shell tex formulas clangd pyright-langserver ruff)
if(APPLE)
  list(APPEND NIB_TESTS lisp)
endif()
foreach(group ${NIB_TESTS})
  add_test(NAME ${group} COMMAND nib_tests ${group})
endforeach()

set(NIB_UI src/ui/app.cpp src/ui/assist.cpp src/ui/graph.cpp src/ui/kernel.cpp src/ui/lang.cpp src/ui/notebook.cpp src/ui/picture.cpp src/ui/side.cpp src/ui/script.cpp src/ui/slash.cpp src/ui/view.cpp)

# The nib command, inside of the app
add_executable(nibcli src/cli/main.cpp)
if(LINUX)
  target_sources(nibcli PRIVATE src/linux/desktop.cpp)
endif()
target_include_directories(nibcli PRIVATE ${CMAKE_BINARY_DIR}/generated)
target_link_libraries(nibcli PRIVATE nibcore)
set_target_properties(nibcli PROPERTIES OUTPUT_NAME nib RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/cli)
if(WIN32 OR LINUX)
  set_target_properties(nibcli PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/Nib/bin RUNTIME_OUTPUT_DIRECTORY_RELEASE ${CMAKE_BINARY_DIR}/Nib/bin)
endif()

# The window. Another system adds its own block here.
if(APPLE)
  add_executable(Nib MACOSX_BUNDLE src/mac/main.mm src/mac/renderer.mm ${NIB_UI})
  target_include_directories(Nib PRIVATE ${CMAKE_BINARY_DIR}/generated)
  target_compile_options(Nib PRIVATE $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
  target_link_libraries(Nib PRIVATE nibcore "-framework AppKit" "-framework Metal" "-framework QuartzCore"
    "-framework CoreText" "-framework ImageIO" "-framework UniformTypeIdentifiers" "-framework Carbon")
  if(NIB_WASM)
    set(BUNDLE_WASMTIME COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_BUNDLE_CONTENT_DIR:Nib>/Frameworks $<TARGET_BUNDLE_CONTENT_DIR:Nib>/Resources/licenses
      COMMAND ${CMAKE_COMMAND} -E copy ${WASMTIME_LIB} $<TARGET_BUNDLE_CONTENT_DIR:Nib>/Frameworks/libwasmtime.dylib
      COMMAND ${CMAKE_COMMAND} -E copy ${WASMTIME_DIR}/LICENSE $<TARGET_BUNDLE_CONTENT_DIR:Nib>/Resources/licenses/wasmtime.txt)
  endif()
  # A new nib command is bundled and signed too, which happens after linking
  set_target_properties(Nib PROPERTIES MACOSX_BUNDLE_INFO_PLIST ${CMAKE_SOURCE_DIR}/src/mac/Info.plist.in LINK_DEPENDS $<TARGET_FILE:nibcli>)
  add_custom_command(TARGET Nib POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/resources $<TARGET_BUNDLE_CONTENT_DIR:Nib>/Resources
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_SOURCE_DIR}/LICENSE $<TARGET_BUNDLE_CONTENT_DIR:Nib>/Resources/LICENSE.txt
    ${BUNDLE_WASMTIME}
    COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_BUNDLE_CONTENT_DIR:Nib>/Helpers
    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:nibcli> $<TARGET_BUNDLE_CONTENT_DIR:Nib>/Helpers/nib
    COMMAND codesign --force --sign - $<TARGET_BUNDLE_CONTENT_DIR:Nib>/Helpers/nib
    COMMAND codesign --force --sign - $<TARGET_BUNDLE_DIR:Nib>
    COMMENT "Bundling fonts and signing")
else()
  # Draws SVGs, which these systems cannot do by themselves. This commit is the first that can be kept from opening files.
  include(FetchContent)
  set(LUNASVG_DISABLE_EXTERNAL_RESOURCES ON CACHE BOOL "" FORCE)
  set(LUNASVG_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
  set(BUILD_SHARED_LIBS OFF)
  FetchContent_Declare(lunasvg GIT_REPOSITORY https://github.com/sammycage/lunasvg.git GIT_TAG 470e78e2953dcf0d4b46322d64eed6ca84156fec)
  FetchContent_MakeAvailable(lunasvg)
  if(LINUX)
    # Opens the window. Linked in, because few distributions have a recent one. It loads X11 and Wayland while it runs.
    foreach(off SDL_SHARED SDL_AUDIO SDL_GPU SDL_RENDER SDL_CAMERA SDL_JOYSTICK SDL_HAPTIC SDL_HIDAPI SDL_SENSOR SDL_POWER SDL_TESTS SDL_EXAMPLES SDL_TEST_LIBRARY SDL_INSTALL)
      set(${off} OFF CACHE BOOL "" FORCE)
    endforeach()
    set(SDL_STATIC ON CACHE BOOL "" FORCE)
    FetchContent_Declare(SDL3 URL https://github.com/libsdl-org/SDL/releases/download/release-3.4.18/SDL3-3.4.18.tar.gz URL_HASH SHA256=9c75cf16330322c217dedd2e0609f1124f1b54b8633e763467b4684d0f4334a3 DOWNLOAD_EXTRACT_TIMESTAMP ON)
    FetchContent_MakeAvailable(SDL3)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(FONTS REQUIRED IMPORTED_TARGET freetype2 harfbuzz fontconfig)
    set(NIB_WINDOW src/linux/main.cpp src/linux/desktop.cpp src/linux/pictures.cpp src/linux/renderer.cpp)
    set(NIB_WINDOW_LIBS SDL3::SDL3-static PkgConfig::FONTS plutovg::plutovg GL)
    set(WASMTIME_AS libwasmtime.so)
    set(BUNDLE_SDL COMMAND ${CMAKE_COMMAND} -E copy ${SDL3_SOURCE_DIR}/LICENSE.txt ${CMAKE_BINARY_DIR}/Nib/resources/licenses/sdl.txt)
    target_link_options(nibcore PUBLIC -static-libstdc++ -static-libgcc)  # runs on systems with older ones
  else()
    set(NIB_WINDOW WIN32 src/win/main.cpp src/win/pictures.cpp src/win/renderer.cpp src/win/Nib.rc src/win/Nib.manifest)
    set(NIB_WINDOW_LIBS d3d11 dxgi d3dcompiler dwrite windowscodecs dwmapi comctl32 dbghelp imm32 propsys uuid gdi32 advapi32)
    set(WASMTIME_AS wasmtime.dll)
  endif()
  add_executable(Nib ${NIB_WINDOW} ${NIB_UI})
  target_include_directories(Nib PRIVATE ${CMAKE_BINARY_DIR}/generated)
  target_link_libraries(Nib PRIVATE nibcore lunasvg::lunasvg ${NIB_WINDOW_LIBS})
  if(MSVC)  # names for crash reports, kept beside the build and not in the download
    target_compile_options(Nib PRIVATE /Zi)
    target_link_options(Nib PRIVATE /DEBUG /OPT:REF /OPT:ICF /INCREMENTAL:NO)
    set_target_properties(Nib PROPERTIES PDB_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR} PDB_OUTPUT_DIRECTORY_RELEASE ${CMAKE_BINARY_DIR})
  endif()
  set_target_properties(Nib PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/Nib RUNTIME_OUTPUT_DIRECTORY_RELEASE ${CMAKE_BINARY_DIR}/Nib)
  if(NIB_WASM)
    set(BUNDLE_WASMTIME COMMAND ${CMAKE_COMMAND} -E copy ${WASMTIME_LIB} $<TARGET_FILE_DIR:Nib>/${WASMTIME_AS}
      COMMAND ${CMAKE_COMMAND} -E copy ${WASMTIME_DIR}/LICENSE $<TARGET_FILE_DIR:Nib>/resources/licenses/wasmtime.txt)
  endif()
  add_custom_command(TARGET Nib POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/resources $<TARGET_FILE_DIR:Nib>/resources
    COMMAND ${CMAKE_COMMAND} -E rm -f $<TARGET_FILE_DIR:Nib>/resources/Nib.icns
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_SOURCE_DIR}/LICENSE $<TARGET_FILE_DIR:Nib>/LICENSE.txt
    COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:Nib>/resources/licenses
    ${BUNDLE_SDL}
    COMMAND ${CMAKE_COMMAND} -E copy ${lunasvg_SOURCE_DIR}/LICENSE $<TARGET_FILE_DIR:Nib>/resources/licenses/lunasvg.txt
    COMMAND ${CMAKE_COMMAND} -E copy ${lunasvg_SOURCE_DIR}/plutovg/LICENSE $<TARGET_FILE_DIR:Nib>/resources/licenses/plutovg.txt
    COMMAND ${CMAKE_COMMAND} -E copy ${lunasvg_SOURCE_DIR}/plutovg/source/FTL.TXT $<TARGET_FILE_DIR:Nib>/resources/licenses/freetype.txt
    ${BUNDLE_WASMTIME}
    COMMENT "Copying fonts and licences")
endif()

add_dependencies(Nib nibcli)

find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
  add_test(NAME portable COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/portable.py)
  add_test(NAME ui COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/ui_tests.py $<TARGET_FILE:Nib>)
endif()
