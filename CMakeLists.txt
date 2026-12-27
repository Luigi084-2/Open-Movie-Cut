cmake_minimum_required(VERSION 3.22)
# macOS: a universal build needs -DCMAKE_OSX_ARCHITECTURES="x86_64;arm64".
set(CMAKE_OSX_DEPLOYMENT_TARGET 13.0 CACHE STRING "Oldest macOS supported")
project(open-movie-cut VERSION 0.10.0 LANGUAGES C CXX)
set(OMC_CHANNEL "beta" CACHE STRING "Shown after the version number")
set(OMC_REPO "Luigi084-2/Open-Movie-Cut" CACHE STRING "GitHub repository used for updates")
set(FFMPEG_ROOT "" CACHE PATH "Folder holding FFmpeg's include/ and lib/")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Qt6 6.4 REQUIRED COMPONENTS Core Gui Widgets Network Svg LinguistTools Test)
if(APPLE)
  enable_language(OBJCXX)
  set(CMAKE_OBJCXX_STANDARD 20)
  set(MOLTENVK_ROOT "" CACHE PATH "Folder holding MoltenVK's include/ and lib/")
endif()
find_package(Threads REQUIRED)
qt_standard_project_setup()

add_library(ffmpeg INTERFACE)
find_path(FFMPEG_INC libavcodec/avcodec.h HINTS ${FFMPEG_ROOT}/include REQUIRED)
target_include_directories(ffmpeg SYSTEM INTERFACE ${FFMPEG_INC})
foreach(l avdevice avfilter avformat avcodec swscale swresample avutil)
  find_library(FF_${l} ${l} HINTS ${FFMPEG_ROOT}/lib REQUIRED)
  target_link_libraries(ffmpeg INTERFACE ${FF_${l}})
endforeach()
find_path(VULKAN_INC vulkan/vulkan.h HINTS $ENV{VULKAN_SDK}/Include ${VULKAN_HEADERS_ROOT}/include ${MOLTENVK_ROOT}/include REQUIRED)

add_library(thirdparty STATIC src/engine/miniaudio.c third_party/monocypher/monocypher.c third_party/monocypher/monocypher-ed25519.c
  third_party/ufbx/ufbx.c third_party/cgltf/cgltf.c)
target_include_directories(thirdparty SYSTEM PUBLIC third_party/miniaudio third_party/monocypher third_party/ufbx third_party/cgltf)
target_link_libraries(thirdparty PUBLIC Threads::Threads ${CMAKE_DL_LIBS})
if(UNIX AND NOT APPLE)
  target_link_libraries(thirdparty PUBLIC m)
endif()

file(READ packaging/update_public_key.txt OMC_UPDATE_KEY)
string(STRIP "${OMC_UPDATE_KEY}" OMC_UPDATE_KEY)

# OpenCASCADE reads the STEP, IGES and BREP files. Optional.
option(OMC_STEP "Read STEP files (needs OpenCASCADE)" ON)
if(OMC_STEP)
  find_package(OpenCASCADE CONFIG REQUIRED)
endif()

# ncnn runs the network that draws the missing pictures (slow motion, 30 to 60 fps). Optional.
option(OMC_FRAMEGEN "Generate the missing pictures (needs ncnn)" ON)
set(NCNN_ROOT "" CACHE PATH "Folder holding ncnn's include/ and lib/")
if(OMC_FRAMEGEN)
  find_path(NCNN_INC net.h HINTS ${NCNN_ROOT}/include/ncnn PATH_SUFFIXES ncnn REQUIRED)
  find_library(NCNN_LIB ncnn HINTS ${NCNN_ROOT}/lib REQUIRED)
endif()

add_library(omccore STATIC
  src/render/FrameGen.cpp
  src/core/Curves.cpp
  src/render/ParticleRenderer.cpp
  src/render/Soft.cpp src/render/Drawing.cpp
  src/core/Object3D.cpp src/core/Style.cpp src/core/Retime.cpp src/media/Mesh.cpp src/media/Rig.cpp src/media/RigReader.cpp src/render/Renderer3D.cpp src/render/Trace.cpp
  src/core/Model.cpp src/core/Effects.cpp src/core/Edit.cpp src/core/Document.cpp src/core/Document.h
  src/media/Media.cpp src/media/AudioMixer.cpp src/media/AssetCache.cpp src/media/AssetCache.h src/media/Proxies.cpp src/media/Proxies.h
  src/render/CpuCompositor.cpp src/render/VulkanCompositor.cpp src/render/FrameRenderer.cpp src/render/Layout.cpp src/render/ColourSpace.cpp src/core/Subtitles.cpp
  src/media/SoundFx.cpp src/media/SoundSync.cpp src/track/ObjectTracker.cpp
  src/engine/Exporter.cpp src/engine/Exporter.h src/engine/Playback.cpp src/engine/Playback.h
  src/live/LiveModel.cpp src/live/AudioInput.cpp src/live/Feed.cpp src/live/Sink.cpp src/live/LiveEngine.cpp src/live/LiveEngine.h
  src/update/Updater.cpp src/update/Updater.h)
if(WIN32)
  target_link_libraries(omccore PUBLIC crypt32 dwmapi user32)
elseif(APPLE)
  target_sources(omccore PRIVATE src/live/MacCapture.mm)
  set_source_files_properties(src/live/MacCapture.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
  foreach(f Foundation CoreGraphics CoreMedia CoreVideo CoreAudio AVFoundation ScreenCaptureKit)
    target_link_libraries(omccore PUBLIC "-framework ${f}")
  endforeach()
  if(MOLTENVK_ROOT) # lets a build run from its folder
    target_compile_definitions(omccore PRIVATE OMC_MOLTENVK="${MOLTENVK_ROOT}/lib/libMoltenVK.dylib")
  endif()
endif()
target_include_directories(omccore PUBLIC src)
target_include_directories(omccore SYSTEM PRIVATE ${VULKAN_INC})
target_link_libraries(omccore PUBLIC Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Network ffmpeg thirdparty)
if(OMC_STEP)
  add_library(omcstep STATIC src/media/StepReader.cpp)
  target_include_directories(omcstep PRIVATE src)
  target_include_directories(omcstep SYSTEM PRIVATE ${OpenCASCADE_INCLUDE_DIR})
  if(MSVC)
    target_compile_options(omcstep PRIVATE /utf-8 /permissive- /Zc:__cplusplus /wd4996)
    target_compile_definitions(omcstep PRIVATE NOMINMAX _USE_MATH_DEFINES WIN32_LEAN_AND_MEAN)
  endif()
  target_link_libraries(omcstep PRIVATE Qt6::Gui TKDESTEP TKDEIGES TKXCAF TKLCAF TKMesh TKBRep TKTopAlgo TKXSBase TKG3d TKMath TKernel)
  target_link_libraries(omccore PRIVATE omcstep)
  if(UNIX AND NOT APPLE) # lets a build run from its folder: the libraries need each other
    target_link_options(omccore INTERFACE -Wl,--disable-new-dtags)
  endif()
  target_compile_definitions(omccore PUBLIC OMC_STEP)
endif()
if(OMC_FRAMEGEN)
  set_source_files_properties(src/render/FrameGen.cpp PROPERTIES INCLUDE_DIRECTORIES "${NCNN_INC}"
    COMPILE_DEFINITIONS "OMC_FRAMEGEN;OMC_MODEL_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/third_party/rife\"")
  target_link_libraries(omccore PRIVATE ${NCNN_LIB})
  if(APPLE) # a static library there, with what it uses
    foreach(l glslang openmp)
      find_library(NCNN_${l} ${l} HINTS ${NCNN_ROOT}/lib REQUIRED)
      target_link_libraries(omccore PRIVATE ${NCNN_${l}})
    endforeach()
    target_link_options(omccore INTERFACE "LINKER:-U,_vkGetInstanceProcAddr") # only there when MoltenVK is linked; it is loaded by name
  endif()
endif()
target_compile_definitions(omccore PUBLIC OMC_VERSION="${PROJECT_VERSION}" OMC_CHANNEL="${OMC_CHANNEL}" OMC_REPO="${OMC_REPO}"
  OMC_UPDATE_KEY="${OMC_UPDATE_KEY}" QT_NO_CAST_TO_ASCII)
if(CMAKE_OSX_ARCHITECTURES)
  set(cpus "${CMAKE_OSX_ARCHITECTURES}")
else()
  set(cpus "${CMAKE_SYSTEM_PROCESSOR}")
endif()
if(cpus MATCHES "x86_64|AMD64")
  target_sources(omccore PRIVATE src/render/TraceAvx2.cpp)
  target_compile_definitions(omccore PRIVATE OMC_HAS_AVX2)
  if(MSVC)
    set_source_files_properties(src/render/TraceAvx2.cpp PROPERTIES COMPILE_OPTIONS "/fp:fast;/arch:AVX2")
  elseif(APPLE) # the options of one processor out of two
    set_source_files_properties(src/render/TraceAvx2.cpp PROPERTIES COMPILE_FLAGS "-O3 -ffast-math -Xarch_x86_64 -mavx2 -Xarch_x86_64 -mfma")
  else()
    set_source_files_properties(src/render/TraceAvx2.cpp PROPERTIES COMPILE_OPTIONS "-O3;-ffast-math;-mavx2;-mfma")
  endif()
endif()
if(MSVC)
  set_source_files_properties(src/render/CpuCompositor.cpp src/render/Trace.cpp PROPERTIES COMPILE_OPTIONS "/fp:fast")
  target_compile_options(omccore PUBLIC /utf-8 /W3 /permissive- /Zc:__cplusplus)
  target_compile_definitions(omccore PUBLIC NOMINMAX _USE_MATH_DEFINES WIN32_LEAN_AND_MEAN)
else()
  set_source_files_properties(src/render/CpuCompositor.cpp src/render/Trace.cpp PROPERTIES COMPILE_OPTIONS "-O3;-ffast-math")
  target_compile_options(omccore PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
endif()

add_library(omcui STATIC
  src/ui/Theme.cpp src/ui/Theme.h src/ui/MainWindow.cpp src/ui/MainWindow.h
  src/ui/TimelineWidget.cpp src/ui/TimelineWidget.h src/ui/MediaBin.cpp src/ui/MediaBin.h
  src/ui/Inspector.cpp src/ui/Inspector.h src/ui/StudioWindow.cpp src/ui/StudioWindow.h src/ui/StudioCanvas.cpp src/ui/StudioCanvas.h src/ui/UpdateDialog.cpp src/ui/UpdateDialog.h src/ui/ObjectPanel.cpp src/ui/ObjectPanel.h src/ui/ObjectHandles.cpp src/ui/ObjectHandles.h src/ui/Widgets.cpp src/ui/Widgets.h src/ui/RampEditor.cpp src/ui/RampEditor.h src/ui/AnglesPanel.cpp src/ui/CurvesPanel.cpp src/ui/AnglesPanel.h src/ui/EffectsPanel.cpp src/ui/EffectsPanel.h src/ui/PreviewPanel.cpp src/ui/PreviewPanel.h
  src/ui/ExportDialog.cpp src/ui/ExportDialog.h src/ui/ProjectDialog.cpp src/ui/ProjectDialog.h)
target_link_libraries(omcui PUBLIC omccore Qt6::Svg)
qt_add_executable(open-movie-cut WIN32 src/ui/main.cpp)
target_link_libraries(open-movie-cut PRIVATE omcui)
qt_add_resources(open-movie-cut res PREFIX "/" BASE resources FILES resources/open-movie-cut.svg resources/check.svg)
qt_add_translations(open-movie-cut TS_FILES translations/omc_fr.ts RESOURCE_PREFIX "/i18n"
  LUPDATE_OPTIONS -no-obsolete -extensions cpp,h,mm SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src)
if(WIN32)
  configure_file(packaging/windows/app.rc.in app.rc @ONLY)
  target_sources(open-movie-cut PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/app.rc)
elseif(APPLE)
  set_source_files_properties(packaging/macos/open-movie-cut.icns PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
  target_sources(open-movie-cut PRIVATE packaging/macos/open-movie-cut.icns)
  set_target_properties(open-movie-cut PROPERTIES MACOSX_BUNDLE ON MACOSX_BUNDLE_INFO_PLIST ${CMAKE_CURRENT_SOURCE_DIR}/packaging/macos/Info.plist.in)
endif()

enable_testing()
qt_add_executable(omc-tests tests/tests.cpp)
target_link_libraries(omc-tests PRIVATE omccore Qt6::Test)
target_compile_definitions(omc-tests PRIVATE OMC_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/tests/data")
add_test(NAME omc-tests COMMAND omc-tests)
add_test(NAME omc-tests-avx2 COMMAND omc-tests)
set_tests_properties(omc-tests-avx2 PROPERTIES ENVIRONMENT "OMC_TEST_CPU=avx2")
qt_add_executable(omc-ui-tests tests/ui_tests.cpp)
target_link_libraries(omc-ui-tests PRIVATE omcui Qt6::Test)
target_compile_definitions(omc-ui-tests PRIVATE OMC_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/tests/data")
add_test(NAME omc-ui-tests COMMAND omc-ui-tests)
