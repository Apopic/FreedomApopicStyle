# For more information about using CMake with Android Studio, read the
# documentation: https://d.android.com/studio/projects/add-native-code.html.
# For more examples on how to use CMake, see https://github.com/android/ndk-samples.

# Sets the minimum CMake version required for this project.
cmake_minimum_required(VERSION 3.22.1)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Declares the project name. The project name can be accessed via ${ PROJECT_NAME},
# Since this is the top level CMakeLists.txt, the project name is also accessible
# with ${CMAKE_PROJECT_NAME} (both CMake variables are in-sync within the top level
# build script scope).
function(fas_dependency name fallback)
    if(NOT DEFINED ${name})
        if(DEFINED ENV{${name}})
            set(fallback "$ENV{${name}}")
        endif()
        file(TO_CMAKE_PATH "${fallback}" default_path)
        set(${name} "${default_path}" CACHE PATH "FreedomApopicStyle dependency path")
    endif()
endfunction()

fas_dependency(FasStbHeaders "C:/vcpkg/installed/x64-windows-static/include")   # stb・dr_libs (ヘッダーだけのライブラリ)
fas_dependency(FasSocketHeaders "C:/Socket_h-main/include")
fas_dependency(FasJsonHeaders "C:/json/include")
fas_dependency(FasZipHeaders "C:/cppunzip-main")
fas_dependency(FasLibarrierHeaders "C:/libarrier-main/include")
fas_dependency(FasMagicEnumHeaders "C:/magic_enum-v0.9.8/include")
fas_dependency(FasFastFloatHeaders "C:/fast_float")

project("freedomapopicstyle")

# Creates and names a library, sets it as either STATIC
# or SHARED, and provides the relative paths to its source code.
# You can define multiple libraries, and CMake builds them for you.
# Gradle automatically packages shared libraries with your APK.
#
# In this top level CMakeLists.txt, ${CMAKE_PROJECT_NAME} is used to define
# the target library name; in the sub-module's CMakeLists.txt, ${PROJECT_NAME}
# is preferred for the same purpose.
#
# In order to load a library into your app from Java/Kotlin, you must call
# System.loadLibrary() and pass the name of the library defined here;
# for GameActivity/NativeActivity derived applications, the same library name must be
# used in the AndroidManifest.xml file.
# PC 版と同じソースをそのまま使う (このプロジェクトは FreedomApopicStyle/Android にあり、ソースは 5 つ上のフォルダ)
set(FAS_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../../..")
include_directories("${FAS_ROOT}")
file(GLOB FAS_LIBRARY_HEADERS CONFIGURE_DEPENDS "${FAS_ROOT}/Library/*.hpp" "${FAS_ROOT}/Library/*.h")
file(GLOB FAS_GAME_SOURCES CONFIGURE_DEPENDS "${FAS_ROOT}/Scenes/*.cpp" "${FAS_ROOT}/System/*.cpp")
# 描画・音声・入力は Android 専用の実装 (EGL + OpenGL ES 3 / AAudio / NativeActivity)。共通の窓口は Platform/*.hpp
file(GLOB FAS_PLATFORM_SOURCES CONFIGURE_DEPENDS "${FAS_ROOT}/Platform/*.cpp" "${FAS_ROOT}/Platform/Android/*.cpp")
# NativeActivity とゲームのスレッドをつなぐ NDK の部品
add_library(native_app_glue STATIC "${ANDROID_NDK}/sources/android/native_app_glue/android_native_app_glue.c")
target_include_directories(native_app_glue PUBLIC "${ANDROID_NDK}/sources/android/native_app_glue")
# native_app_glue の入口 (ANativeActivity_onCreate) が使われないものとして消されないようにする
set(CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS} -u ANativeActivity_onCreate")
add_library(FreedomApopicStyle
        SHARED
        "${FAS_ROOT}/Main.cpp"
        "${FAS_ROOT}/System.h"
        "${FAS_ROOT}/Game.hpp"
        "${FAS_ROOT}/GameDependencies.hpp"
        "${FAS_ROOT}/SystemCommon.hpp"
        "${FAS_ROOT}/SystemCommon.cpp"
        ${FAS_GAME_SOURCES}
        ${FAS_PLATFORM_SOURCES}
        ${FAS_LIBRARY_HEADERS})

target_include_directories(FreedomApopicStyle PRIVATE
        "${FasSocketHeaders}" "${FasJsonHeaders}" "${FasZipHeaders}" "${FasLibarrierHeaders}"
        "${FasMagicEnumHeaders}" "${FasFastFloatHeaders}" "${FasStbHeaders}")

# Specifies libraries CMake should link to your target library. You
# can link libraries from various origins, such as libraries defined in this
# build script, prebuilt third-party libraries, or Android system libraries.
target_link_libraries(FreedomApopicStyle
        native_app_glue
        android
        log
        EGL
        GLESv3
        aaudio
        z
        m)
target_compile_options(FreedomApopicStyle PRIVATE -ferror-limit=0)
