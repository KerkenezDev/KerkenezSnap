cmake_minimum_required(VERSION 3.24)
project(KerkenezSnap VERSION 0.1.0 LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

# Force static CRT in Release so KerkenezSnap.exe is 100% standalone with zero VC++ redist dependencies.
if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

set(CORE_SOURCES
    src/core/config.cpp
    src/core/app_args.cpp
    src/capture/desktop_capture.cpp
    src/capture/window_snap.cpp
    src/capture/freeform_mask.cpp
    src/capture/color_picker.cpp
    src/markup/markup_model.cpp
    src/markup/markup_renderer.cpp
    src/ocr/winrt_ocr.cpp
    src/recording/recording_utils.cpp
    src/recording/gpu_video_processor.cpp
    src/recording/wasapi_mixer.cpp
    src/recording/mf_encoder.cpp
    src/recording/screen_recorder.cpp
    src/recording/recording_hud.cpp
    src/output/image_export.cpp
    src/output/clipboard.cpp
    src/integration/ifeo.cpp
    src/integration/installer.cpp
    src/overlay/theme.cpp
    src/overlay/overlay_renderer.cpp
    src/overlay/overlay_session.cpp
)

add_library(kerkenez_snap_core STATIC ${CORE_SOURCES})

target_include_directories(kerkenez_snap_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_compile_definitions(kerkenez_snap_core PUBLIC
    UNICODE
    _UNICODE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
    _WIN32_WINNT=0x0A00
    KSNAP_VERSION_STR=L"${PROJECT_VERSION}"
)

if(MSVC)
    set_source_files_properties(src/ocr/winrt_ocr.cpp PROPERTIES COMPILE_OPTIONS "/bigobj")
    set_source_files_properties(src/recording/screen_recorder.cpp PROPERTIES COMPILE_OPTIONS "/bigobj")
    target_compile_options(kerkenez_snap_core PUBLIC
        /W4
        /EHsc
        /permissive-
        /utf-8
        $<$<CONFIG:Release>:/O2;/GL>
    )
    target_link_options(kerkenez_snap_core PUBLIC
        $<$<CONFIG:Release>:/LTCG>
    )
endif()

set(WIN_LIBS
    d3d11
    dxgi
    d2d1
    dwrite
    windowscodecs
    dwmapi
    shcore
    shell32
    ole32
    uuid
    gdi32
    user32
    advapi32
    dxguid
    shlwapi
    runtimeobject
    mfplat
    mfreadwrite
    mfuuid
    avrt
)

target_link_libraries(kerkenez_snap_core PUBLIC ${WIN_LIBS})

add_executable(KerkenezSnap WIN32
    src/main.cpp
    resources/app.rc
    resources/app.manifest
)

target_link_libraries(KerkenezSnap PRIVATE kerkenez_snap_core)

add_executable(KerkenezSnapTests
    tests/tests_main.cpp
)

target_link_libraries(KerkenezSnapTests PRIVATE kerkenez_snap_core)
