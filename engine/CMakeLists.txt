cmake_minimum_required(VERSION 3.16)

if(DEFINED ENV{VITASDK} AND NOT DEFINED CMAKE_TOOLCHAIN_FILE)
  set(CMAKE_TOOLCHAIN_FILE "$ENV{VITASDK}/share/vita.toolchain.cmake" CACHE PATH "toolchain file")
endif()

project(ihanashi_psv C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include("${VITASDK}/share/vita.cmake" REQUIRED)

set(VITA_APP_NAME "传述之魔女")
set(VITA_TITLEID  "IHAN00001")
set(VITA_VERSION  "01.00")

# Give homebrew generous heap for texture/font/audio caches
set(VITA_MKSFOEX_FLAGS "${VITA_MKSFOEX_FLAGS} -d PARENTAL_LEVEL=1 -d ATTRIBUTE2=12")

add_executable(${PROJECT_NAME}
  src/main.cpp
  src/pak.cpp
  src/assets.cpp
  src/audio.cpp
  src/text.cpp
  src/video.cpp
  src/vm.cpp
  src/ui.cpp
)

target_include_directories(${PROJECT_NAME} PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
  $ENV{VITASDK}/arm-vita-eabi/include/SDL2
)

target_compile_options(${PROJECT_NAME} PRIVATE -O2 -Wall -Wno-unused-parameter)

target_link_libraries(${PROJECT_NAME}
  SDL2_mixer
  SDL2_ttf
  SDL2_image
  SDL2
  opusfile
  opus
  vorbisfile
  vorbis
  ogg
  mpg123
  FLAC
  modplug
  mikmod
  xmp
  freetype
  harfbuzz
  png
  jpeg
  webpdemux
  webp
  sharpyuv
  bz2
  z
  m
  SceAvPlayer_stub
  SceAudiodec_stub
  SceVideodec_stub
  SceAudio_stub
  SceAudioIn_stub
  SceCtrl_stub
  SceTouch_stub
  SceMotion_stub
  SceDisplay_stub
  SceGxm_stub
  SceSysmodule_stub
  SceCommonDialog_stub
  SceAppMgr_stub
  ScePower_stub
  SceIofilemgr_stub
  SceKernelThreadMgr_stub
  SceHid_stub
  SceIme_stub
  pthread
)

vita_create_self(eboot.bin ${PROJECT_NAME} UNSAFE)

# Package VPK: assets are bundled from ASSET_STAGE_DIR (either demo subset or full build_assets)
set(ASSET_STAGE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../build_assets" CACHE PATH "Staged assets dir")

vita_create_vpk(${PROJECT_NAME}.vpk ${VITA_TITLEID} eboot.bin
  VERSION ${VITA_VERSION}
  NAME ${VITA_APP_NAME}
  FILE sce_sys/icon0.png sce_sys/icon0.png
  FILE sce_sys/pic0.png sce_sys/pic0.png
  FILE sce_sys/livearea/contents/bg.png sce_sys/livearea/contents/bg.png
  FILE sce_sys/livearea/contents/startup.png sce_sys/livearea/contents/startup.png
  FILE sce_sys/livearea/contents/template.xml sce_sys/livearea/contents/template.xml
  FILE ${ASSET_STAGE_DIR} assets
)
