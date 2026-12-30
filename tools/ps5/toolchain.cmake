# toolchain.cmake: builds the game for the PlayStation 5. tools/ps5/build.sh uses it.
#
# These environment variables name what it needs; docs/PS5.md says where each is from:
#     PS5_PAYLOAD_SDK      ps5-payload-sdk: the C library and the console's libraries to link against
#     PS5_APP_TEMPLATE     ps5-native-app-boilerplate: the compiler's options and the start of a native app
#     PS5_OPENGL           ps5-opengl: OpenGL
#     TT_LLVM              LLVM 18, which also reads the layouts of the game's classes (tools/assets/layout.py)
set(CMAKE_SYSTEM_NAME FreeBSD)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(TT_PS5 ON)

set(CMAKE_C_COMPILER $ENV{PS5_APP_TEMPLATE}/tooling/prospero-clang18)
set(CMAKE_CXX_COMPILER $ENV{PS5_APP_TEMPLATE}/tooling/prospero-clang18)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
# The frame pointers are for src/platform/ps5/host_crash.c. An app is loaded at a random address.
set(CMAKE_C_FLAGS_INIT "-fPIC -fno-omit-frame-pointer -ffunction-sections -fdata-sections")
set(CMAKE_CXX_FLAGS_INIT "-frtti -fexceptions -fPIC -fno-omit-frame-pointer -ffunction-sections -fdata-sections")

set(CMAKE_FIND_ROOT_PATH $ENV{PS5_PAYLOAD_SDK}/target)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
