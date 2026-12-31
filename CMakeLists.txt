cmake_minimum_required(VERSION 3.25)
project(OpenUnderworld VERSION 0.85.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(OU_BUILD_TESTS "Build unit tests" ON)
option(OU_SANITIZE "Build with ASan+UBSan" OFF)
option(OU_LTO "Link-time optimisation (IPO) for Release / RelWithDebInfo builds, Jolt and FidelityFX included" ON)

# IPO per configuration, so Debug and sanitizer builds never get it. Set before any target (Jolt, ou_ffx included).
if(OU_LTO AND NOT OU_SANITIZE)
  include(CheckIPOSupported)
  check_ipo_supported(RESULT OU_IPO_OK OUTPUT OU_IPO_ERR LANGUAGES CXX)
  if(OU_IPO_OK)
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO ON)
  else()
    message(STATUS "OU_LTO: IPO not supported by this toolchain (${OU_IPO_ERR}), building without")
  endif()
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  add_compile_options(-Wall -Wextra -Wpedantic)
  if(OU_SANITIZE)
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
  endif()
endif()

find_package(ZLIB REQUIRED)

add_library(ou_cdc STATIC src/cdc/Cdc.cpp)
target_include_directories(ou_cdc PUBLIC src)
target_link_libraries(ou_cdc PUBLIC ZLIB::ZLIB)

if(OU_BUILD_TESTS)
  enable_testing()
  find_package(GTest REQUIRED)
  add_executable(ou_tests tests/test_cdc.cpp)
  target_link_libraries(ou_tests PRIVATE ou_cdc GTest::gtest_main)
  include(GoogleTest)
  gtest_discover_tests(ou_tests)
endif()

# ---- ou-viewer: SDL3 + OpenGL 4.6 core (libepoxy) ------------------------------------
find_package(SDL3 REQUIRED CONFIG)
find_package(glm REQUIRED CONFIG)
find_package(PkgConfig REQUIRED)
pkg_check_modules(EPOXY REQUIRED IMPORTED_TARGET epoxy)

add_library(ou_placeholder STATIC src/scene/Placeholder.cpp)
target_include_directories(ou_placeholder PUBLIC src)

# RenderCommon + the D3D9 SM3 -> GLSL translator of the Original Fidelity path (docs/formats/SHADERS.md).
add_library(ou_render_common STATIC src/render/RenderCommon.cpp src/render/ShaderTranslate.cpp src/render/OriginalShading.cpp
  src/render/Water.cpp src/render/Ocean.cpp src/render/WaterField.cpp src/render/Fluid.cpp src/render/Cortao.cpp
  src/render/TimeOfDay.cpp src/render/Snow.cpp src/render/Clusters.cpp)
target_include_directories(ou_render_common PUBLIC src)
# CORTAO ambient occlusion (third_party/cortao, MIT): CORTAOParameters.h for render/Cortao.cpp only.
target_include_directories(ou_render_common PRIVATE third_party/cortao/src)
# libshaderc compiles translated TRU shaders to SPIR-V at load time (Vulkan backend, shader tests).
pkg_check_modules(SHADERC REQUIRED IMPORTED_TARGET shaderc)
target_link_libraries(ou_render_common PUBLIC SDL3::SDL3 glm::glm ou_formats PRIVATE PkgConfig::SHADERC)
# src/render/sun.glsl (shared sun shadow / RT term) as a C++ raw string for the runtime-compiled shaders (GL, translated).
set(OU_SUN_GLSL_SRC ${CMAKE_CURRENT_SOURCE_DIR}/src/render/sun.glsl)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${OU_SUN_GLSL_SRC})
file(READ ${OU_SUN_GLSL_SRC} OU_SUN_GLSL)
file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/gen/sun_glsl.inc CONTENT "R\"ouglsl(@OU_SUN_GLSL@)ouglsl\"" @ONLY)
target_include_directories(ou_render_common PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/gen)

# Enhanced water / splash / underwater-post GLSL shared by GL (runtime compile) and Vulkan (glslc).
foreach(s water.vert water.tesc water.tese water.frag splash.vert splash_splat.frag splash_screen.vert splash_blur.frag splash_composite.frag
        underwater.glsl uw_medium.glsl atmosphere.glsl filter.glsl screen_overlay.glsl waves.glsl tonemap.glsl ocean.comp fluid.glsl fluid.comp
        water_surface.glsl water_field.comp uw_particles.glsl uw_light.glsl uw_snow.vert uw_snow.frag uw_bubble.vert uw_bubble.frag
        uw_shafts.frag uw_shafts_blur.frag uw_water.frag uw_caustics.vert uw_caustics.frag uw_bloom.frag uw_grade.frag
        sky.vert sky.frag snow_mask.comp)
  set(src ${CMAKE_CURRENT_SOURCE_DIR}/src/render/shaders/${s})
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${src})
  file(READ ${src} OU_WATER_SRC)
  file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/gen/${s}.inc CONTENT "R\"ouwater(@OU_WATER_SRC@)ouwater\"" @ONLY)
endforeach()

add_library(ou_render_gl STATIC src/render/gl/GlRenderer.cpp)
target_link_libraries(ou_render_gl PUBLIC ou_render_common PRIVATE PkgConfig::EPOXY)
target_include_directories(ou_render_gl PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/gen) # tonemap.glsl.inc (post pass)
# CORTAO ambient occlusion on OpenGL (docs/RENDERING.md "Ambient occlusion"): the vendored shader headers
# (third_party/cortao, MIT, unmodified) and our GL compute glue as raw strings (GlRenderer resolves their #includes), the
# 24x24x16 occluder lookup tables (16 and 32 rays) as byte arrays.
set(OU_CORTAO_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/cortao)
foreach(f ${OU_CORTAO_DIR}/src/shaders/CORTAOBase.h ${OU_CORTAO_DIR}/src/shaders/CORTAOPrepass.h
          ${OU_CORTAO_DIR}/src/shaders/CORTAOMainPass.h ${OU_CORTAO_DIR}/src/shaders/CORTAOFilterPass.h
          ${CMAKE_CURRENT_SOURCE_DIR}/src/render/gl/shaders/cortao_common.glsl ${CMAKE_CURRENT_SOURCE_DIR}/src/render/gl/shaders/cortao_prepass.comp
          ${CMAKE_CURRENT_SOURCE_DIR}/src/render/gl/shaders/cortao_main.comp ${CMAKE_CURRENT_SOURCE_DIR}/src/render/gl/shaders/cortao_filter.comp
          ${CMAKE_CURRENT_SOURCE_DIR}/src/render/gl/shaders/cortao_temporal.comp)
  get_filename_component(n ${f} NAME)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${f})
  file(READ ${f} OU_CORTAO_SRC)
  file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/gen/gl_cortao/${n}.inc CONTENT "R\"oucortao(@OU_CORTAO_SRC@)oucortao\"" @ONLY)
endforeach()
foreach(t 24x24x16x16_R16_UINT 24x24x16x32_R32_UINT)
  set(f ${OU_CORTAO_DIR}/tables/occluder/${t}.bin)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${f})
  file(READ ${f} OU_CORTAO_HEX HEX)
  string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," OU_CORTAO_HEX "${OU_CORTAO_HEX}")
  file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/gen/gl_cortao/${t}.inc CONTENT "@OU_CORTAO_HEX@" @ONLY)
endforeach()

# ---- ou_render_vk: Vulkan 1.3 backend; SPIR-V compiled at build time by glslc and embedded ----
find_package(Vulkan REQUIRED COMPONENTS glslc)
set(OU_VK_SPV_DIR ${CMAKE_CURRENT_BINARY_DIR}/vk_shaders)
file(MAKE_DIRECTORY ${OU_VK_SPV_DIR})
set(OU_VK_SPV)
foreach(s scene.vert scene.frag text.vert text.frag line.vert line.frag shadow.vert shadow.frag post.vert post.frag
        prepass.vert prepass.frag fsr_mask.vert fsr_mask.frag fsr_camera.frag fsr_fx.frag fsr_splash.frag screen_overlay.frag)
  set(src ${CMAKE_CURRENT_SOURCE_DIR}/src/render/vk/shaders/${s})
  add_custom_command(OUTPUT ${OU_VK_SPV_DIR}/${s}.inc
                     COMMAND ${Vulkan_GLSLC_EXECUTABLE} --target-env=vulkan1.3 -O -mfmt=num -I ${CMAKE_CURRENT_SOURCE_DIR}/src/render -o ${OU_VK_SPV_DIR}/${s}.inc ${src}
                     DEPENDS ${src} ${OU_SUN_GLSL_SRC} ${CMAKE_CURRENT_SOURCE_DIR}/src/render/shaders/underwater.glsl
                             ${CMAKE_CURRENT_SOURCE_DIR}/src/render/shaders/atmosphere.glsl
                             ${CMAKE_CURRENT_SOURCE_DIR}/src/render/shaders/filter.glsl
                             ${CMAKE_CURRENT_SOURCE_DIR}/src/render/shaders/screen_overlay.glsl
                             ${CMAKE_CURRENT_SOURCE_DIR}/src/render/shaders/tonemap.glsl
                             ${CMAKE_CURRENT_SOURCE_DIR}/src/render/shaders/uw_medium.glsl
                             ${CMAKE_CURRENT_SOURCE_DIR}/src/render/shaders/waves.glsl VERBATIM)
  list(APPEND OU_VK_SPV ${OU_VK_SPV_DIR}/${s}.inc)
endforeach()
# Original particle effects (src/fx sprites).
foreach(s fx.vert fx.frag)
  set(src ${CMAKE_CURRENT_SOURCE_DIR}/src/render/vk/shaders/${s})
  add_custom_command(OUTPUT ${OU_VK_SPV_DIR}/${s}.inc
                     COMMAND ${Vulkan_GLSLC_EXECUTABLE} --target-env=vulkan1.3 -O -mfmt=num -o ${OU_VK_SPV_DIR}/${s}.inc ${src}
                     DEPENDS ${src} VERBATIM)
  list(APPEND OU_VK_SPV ${OU_VK_SPV_DIR}/${s}.inc)
endforeach()
# Enhanced water + splash fluid (shared GLSL with GL, -DVULKAN=1 selects the descriptor syntax; water.frag includes
# sun.glsl and shaders/uw_medium.glsl; water.vert and water.frag include shaders/water_surface.glsl (+ waves.glsl);
# ocean.comp: the FFT ocean; water_field.comp: the interactive wave field; fluid.comp, splash.vert and
# splash_composite.frag include shaders/fluid.glsl, fluid.comp also shaders/water_surface.glsl).
foreach(s water.vert water.tesc water.tese water.frag splash.vert splash_splat.frag splash_screen.vert splash_blur.frag
        splash_composite.frag ocean.comp water_field.comp fluid.comp)
  set(src ${CMAKE_CURRENT_SOURCE_DIR}/src/render/shaders/${s})
  add_custom_command(OUTPUT ${OU_VK_SPV_DIR}/${s}.inc
                     COMMAND ${Vulkan_GLSLC_EXECUTABLE} --target-env=vulkan1.3 -O -mfmt=num -I ${CMAKE_CURRENT_SOURCE_DIR}/src/render -o ${OU_VK_SPV_DIR}/${s}.inc ${src}
                     DEPENDS ${src} ${OU_SUN_GLSL_SRC} ${CMAKE_CURRENT_SOURCE_DIR}/src/render/shaders/uw_medium.glsl
                             ${CMAKE_CURRENT_SOURCE_DIR}/src/render/shaders/waves.glsl
                             ${CMAKE_CURRENT_SOURCE_DIR}/src/render/shaders/fluid.glsl
                             ${CMAKE_CURRENT_SOURCE_DIR}/src/render/shaders/water_surface.glsl VERBATIM)
  list(APPEND OU_VK_SPV ${OU_VK_SPV_DIR}/${s}.inc)
endforeach()
# Enhanced under-water particles (render/Water.hpp UwParticlePush): uw_particles.glsl in all; the fragment shaders also
# include the post pass's underwater.glsl (+ waves, uw_medium), sun.glsl, atmosphere.glsl and uw_light.glsl.
foreach(s uw_snow.vert uw_snow.frag uw_bubble.vert uw_bubble.frag)
  set(src ${CMAKE_CURRENT_SOURCE_DIR}/src/render/shaders/${s})
  set(dir ${CMAKE_CURRENT_SOURCE_DIR}/src/render/shaders)
  add_custom_command(OUTPUT ${OU_VK_SPV_DIR}/${s}.inc
                     COMMAND ${Vulkan_GLSLC_EXECUTABLE} --target-env=vulkan1.3 -O -mfmt=num -I ${CMAKE_CURRENT_SOURCE_DIR}/src/render -o ${OU_VK_SPV_DIR}/${s}.inc ${src}
                     DEPENDS ${src} ${OU_SUN_GLSL_SRC} ${dir}/uw_particles.glsl ${dir}/uw_light.glsl ${dir}/underwater.glsl
                             ${dir}/atmosphere.glsl ${dir}/uw_medium.glsl ${dir}/waves.glsl VERBATIM)
  list(APPEND OU_VK_SPV ${OU_VK_SPV_DIR}/${s}.inc)
endforeach()
# Enhanced under-water sun shafts (shaders/underwater.glsl agRays / agRaysBlur: abyssal-garden W_RAYS / W_RBLUR), drawn
# with post.vert and the post layout.
foreach(s uw_shafts.frag uw_shafts_blur.frag)
  set(src ${CMAKE_CURRENT_SOURCE_DIR}/src/render/shaders/${s})
  add_custom_command(OUTPUT ${OU_VK_SPV_DIR}/${s}.inc
                     COMMAND ${Vulkan_GLSLC_EXECUTABLE} --target-env=vulkan1.3 -O -mfmt=num -I ${CMAKE_CURRENT_SOURCE_DIR}/src/render -o ${OU_VK_SPV_DIR}/${s}.inc ${src}
                     DEPENDS ${src} ${OU_SUN_GLSL_SRC} ${CMAKE_CURRENT_SOURCE_DIR}/src/render/shaders/underwater.glsl
                             ${CMAKE_CURRENT_SOURCE_DIR}/src/render/shaders/atmosphere.glsl
                             ${CMAKE_CURRENT_SOURCE_DIR}/src/render/shaders/uw_medium.glsl
                             ${CMAKE_CURRENT_SOURCE_DIR}/src/render/shaders/waves.glsl VERBATIM)
  list(APPEND OU_VK_SPV ${OU_VK_SPV_DIR}/${s}.inc)
endforeach()
# Enhanced snow mask (render/Snow.hpp): the same compute source as GL, Vulkan bindings under VULKAN.
add_custom_command(OUTPUT ${OU_VK_SPV_DIR}/snow_mask.comp.inc
                   COMMAND ${Vulkan_GLSLC_EXECUTABLE} --target-env=vulkan1.3 -O -mfmt=num -o ${OU_VK_SPV_DIR}/snow_mask.comp.inc
                           ${CMAKE_CURRENT_SOURCE_DIR}/src/render/shaders/snow_mask.comp
                   DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/render/shaders/snow_mask.comp VERBATIM)
list(APPEND OU_VK_SPV ${OU_VK_SPV_DIR}/snow_mask.comp.inc)
# GPU culling (VkCull.cpp): cull.comp once per STAGE, the depth pyramid from single-sampled and MSAA sources.
foreach(v "cull_0 cull -DSTAGE=0" "cull_1 cull -DSTAGE=1" "cull_2 cull -DSTAGE=2" "cull_3 cull -DSTAGE=3" "cull_4 cull -DSTAGE=4"
        "cull_pyramid cull_pyramid -DOU_SINGLE" "cull_pyramid_ms cull_pyramid -DOU_MSAA")
  separate_arguments(v)
  list(GET v 0 name)
  list(GET v 1 file)
  list(GET v 2 def)
  set(src ${CMAKE_CURRENT_SOURCE_DIR}/src/render/vk/shaders/${file}.comp)
  add_custom_command(OUTPUT ${OU_VK_SPV_DIR}/${name}.comp.inc
                     COMMAND ${Vulkan_GLSLC_EXECUTABLE} --target-env=vulkan1.3 -O -mfmt=num ${def} -o ${OU_VK_SPV_DIR}/${name}.comp.inc ${src}
                     DEPENDS ${src} VERBATIM)
  list(APPEND OU_VK_SPV ${OU_VK_SPV_DIR}/${name}.comp.inc)
endforeach()
# Enhanced water's animated water texture (abyssal-garden W_WATER; render/Water.hpp agWaterSource), with post.vert.
add_custom_command(OUTPUT ${OU_VK_SPV_DIR}/uw_water.frag.inc
                   COMMAND ${Vulkan_GLSLC_EXECUTABLE} --target-env=vulkan1.3 -O -mfmt=num -o ${OU_VK_SPV_DIR}/uw_water.frag.inc ${CMAKE_CURRENT_SOURCE_DIR}/src/render/shaders/uw_water.frag
                   DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/render/shaders/uw_water.frag VERBATIM)
list(APPEND OU_VK_SPV ${OU_VK_SPV_DIR}/uw_water.frag.inc)
# Enhanced water's floor caustics splatted into the same texture's g channel (render/Water.hpp kAgCausVertices), and the
# time of day backdrop pass (render/TimeOfDay.hpp SkyPush).
foreach(s uw_caustics.vert uw_caustics.frag sky.vert sky.frag)
  set(src ${CMAKE_CURRENT_SOURCE_DIR}/src/render/shaders/${s})
  add_custom_command(OUTPUT ${OU_VK_SPV_DIR}/${s}.inc
                     COMMAND ${Vulkan_GLSLC_EXECUTABLE} --target-env=vulkan1.3 -O -mfmt=num -o ${OU_VK_SPV_DIR}/${s}.inc ${src}
                     DEPENDS ${src} VERBATIM)
  list(APPEND OU_VK_SPV ${OU_VK_SPV_DIR}/${s}.inc)
endforeach()
# Enhanced under-water composite (render/Water.hpp UwGrade): the bloom chain and the final grade, self-contained,
# drawn with post.vert.
foreach(s uw_bloom.frag uw_grade.frag)
  set(src ${CMAKE_CURRENT_SOURCE_DIR}/src/render/shaders/${s})
  add_custom_command(OUTPUT ${OU_VK_SPV_DIR}/${s}.inc
                     COMMAND ${Vulkan_GLSLC_EXECUTABLE} --target-env=vulkan1.3 -O -mfmt=num -o ${OU_VK_SPV_DIR}/${s}.inc ${src}
                     DEPENDS ${src} VERBATIM)
  list(APPEND OU_VK_SPV ${OU_VK_SPV_DIR}/${s}.inc)
endforeach()
# post.frag includes shaders/underwater.glsl (+ waves.glsl, uw_medium.glsl), shaders/atmosphere.glsl, shaders/filter.glsl and
# shaders/tonemap.glsl.
set_property(SOURCE ${OU_VK_SPV_DIR}/post.frag.inc APPEND PROPERTY OBJECT_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/render/shaders/underwater.glsl
             ${CMAKE_CURRENT_SOURCE_DIR}/src/render/shaders/atmosphere.glsl ${CMAKE_CURRENT_SOURCE_DIR}/src/render/shaders/filter.glsl
             ${CMAKE_CURRENT_SOURCE_DIR}/src/render/shaders/uw_medium.glsl ${CMAKE_CURRENT_SOURCE_DIR}/src/render/shaders/waves.glsl
             ${CMAKE_CURRENT_SOURCE_DIR}/src/render/shaders/tonemap.glsl)
# Ray-traced scene variant (-DOU_RT: ray queries against the scene TLAS); only loaded on RT-capable devices.
foreach(stage vert frag)
  set(src ${CMAKE_CURRENT_SOURCE_DIR}/src/render/vk/shaders/scene.${stage})
  add_custom_command(OUTPUT ${OU_VK_SPV_DIR}/scene_rt.${stage}.inc
                     COMMAND ${Vulkan_GLSLC_EXECUTABLE} --target-env=vulkan1.3 -O -mfmt=num -DOU_RT -fshader-stage=${stage} -I ${CMAKE_CURRENT_SOURCE_DIR}/src/render -o ${OU_VK_SPV_DIR}/scene_rt.${stage}.inc ${src}
                     DEPENDS ${src} ${OU_SUN_GLSL_SRC} VERBATIM)
  list(APPEND OU_VK_SPV ${OU_VK_SPV_DIR}/scene_rt.${stage}.inc)
endforeach()
# Enhanced water with ray-traced reflections (-DOU_RT: water.frag traces the TLAS instead of the SSR march).
add_custom_command(OUTPUT ${OU_VK_SPV_DIR}/water_rt.frag.inc
                   COMMAND ${Vulkan_GLSLC_EXECUTABLE} --target-env=vulkan1.3 -O -mfmt=num -DOU_RT -I ${CMAKE_CURRENT_SOURCE_DIR}/src/render -o ${OU_VK_SPV_DIR}/water_rt.frag.inc ${CMAKE_CURRENT_SOURCE_DIR}/src/render/shaders/water.frag
                   DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/render/shaders/water.frag ${OU_SUN_GLSL_SRC}
                           ${CMAKE_CURRENT_SOURCE_DIR}/src/render/shaders/uw_medium.glsl
                           ${CMAKE_CURRENT_SOURCE_DIR}/src/render/shaders/waves.glsl VERBATIM)
list(APPEND OU_VK_SPV ${OU_VK_SPV_DIR}/water_rt.frag.inc)
# Enhanced water tessellated (devices with tessellationShader): water.vert -DOU_TESS passes the undisplaced surface to
# water.tesc / water.tese.
add_custom_command(OUTPUT ${OU_VK_SPV_DIR}/water_tess.vert.inc
                   COMMAND ${Vulkan_GLSLC_EXECUTABLE} --target-env=vulkan1.3 -O -mfmt=num -DOU_TESS -I ${CMAKE_CURRENT_SOURCE_DIR}/src/render -o ${OU_VK_SPV_DIR}/water_tess.vert.inc ${CMAKE_CURRENT_SOURCE_DIR}/src/render/shaders/water.vert
                   DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/render/shaders/water.vert
                           ${CMAKE_CURRENT_SOURCE_DIR}/src/render/shaders/water_surface.glsl
                           ${CMAKE_CURRENT_SOURCE_DIR}/src/render/shaders/waves.glsl VERBATIM)
list(APPEND OU_VK_SPV ${OU_VK_SPV_DIR}/water_tess.vert.inc)
# RT AO / GI (rt_indirect.comp): trace, trace from MSAA depth, denoise.
foreach(def OU_TRACE OU_MS OU_DENOISE OU_PROBES)
  string(REPLACE "OU_TRACE" "rt_indirect" name ${def})
  string(REPLACE "OU_PROBES" "rt_probes" name ${name})
  string(REPLACE "OU_MS" "rt_indirect_ms" name ${name})
  string(REPLACE "OU_DENOISE" "rt_denoise" name ${name})
  set(src ${CMAKE_CURRENT_SOURCE_DIR}/src/render/vk/shaders/rt_indirect.comp)
  add_custom_command(OUTPUT ${OU_VK_SPV_DIR}/${name}.comp.inc
                     COMMAND ${Vulkan_GLSLC_EXECUTABLE} --target-env=vulkan1.3 -O -mfmt=num -D${def} -I ${CMAKE_CURRENT_SOURCE_DIR}/src/render -o ${OU_VK_SPV_DIR}/${name}.comp.inc ${src}
                     DEPENDS ${src} ${OU_SUN_GLSL_SRC} VERBATIM)
  list(APPEND OU_VK_SPV ${OU_VK_SPV_DIR}/${name}.comp.inc)
endforeach()
# CORTAO ambient occlusion (third_party/cortao, MIT; docs/RENDERING.md "Ambient occlusion"): prepass, main pass (sample
# count x ray count permutations), filter, our temporal pass; _ms = MSAA pre-pass targets (sample 0).
set(OU_CORTAO_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/cortao)
set(OU_CORTAO_PERMUTATIONS "prepass|" "prepass_ms|-DOU_MS" "filter|" "temporal|")
foreach(n 8 12 16 32)
  if(n EQUAL 32)
    set(rays 32)
  else()
    set(rays 16)
  endif()
  list(APPEND OU_CORTAO_PERMUTATIONS "main${n}|-DOU_SAMPLES=${n} -DOU_RAYS=${rays}"
       "main${n}_ms|-DOU_SAMPLES=${n} -DOU_RAYS=${rays} -DOU_MS")
endforeach()
foreach(perm ${OU_CORTAO_PERMUTATIONS})
  string(FIND "${perm}" "|" bar)
  string(SUBSTRING "${perm}" 0 ${bar} name)
  math(EXPR bar "${bar} + 1")
  string(SUBSTRING "${perm}" ${bar} -1 defs)
  separate_arguments(defs)
  string(REGEX REPLACE "^(main)[0-9]+.*" "\\1" stage ${name})
  string(REGEX REPLACE "_ms$" "" stage ${stage})
  set(src ${CMAKE_CURRENT_SOURCE_DIR}/src/render/vk/shaders/cortao_${stage}.comp)
  add_custom_command(OUTPUT ${OU_VK_SPV_DIR}/cortao_${name}.comp.inc
                     COMMAND ${Vulkan_GLSLC_EXECUTABLE} --target-env=vulkan1.3 -O -mfmt=num ${defs} -I ${OU_CORTAO_DIR}/src/shaders -o ${OU_VK_SPV_DIR}/cortao_${name}.comp.inc ${src}
                     DEPENDS ${src} ${CMAKE_CURRENT_SOURCE_DIR}/src/render/vk/shaders/cortao_common.glsl
                             ${OU_CORTAO_DIR}/src/shaders/CORTAOBase.h ${OU_CORTAO_DIR}/src/shaders/CORTAOPrepass.h
                             ${OU_CORTAO_DIR}/src/shaders/CORTAOMainPass.h ${OU_CORTAO_DIR}/src/shaders/CORTAOFilterPass.h VERBATIM)
  list(APPEND OU_VK_SPV ${OU_VK_SPV_DIR}/cortao_${name}.comp.inc)
endforeach()
# The occluder lookup tables (24x24x16, 16 / 32 rays) as byte arrays.
foreach(t 24x24x16x16_R16_UINT 24x24x16x32_R32_UINT)
  set(bin ${OU_CORTAO_DIR}/tables/occluder/${t}.bin)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${bin})
  file(READ ${bin} hex HEX)
  string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," hex "${hex}")
  file(CONFIGURE OUTPUT ${OU_VK_SPV_DIR}/cortao_${t}.inc CONTENT "@hex@" @ONLY)
endforeach()
# AMD FSR 3.1.6 upscaling + frame generation (FidelityFX SDK 2.4.0 ffx-api, third_party/fidelityfx-sdk; sets OU_HAS_FSR).
add_subdirectory(third_party/fidelityfx-sdk)
set(OU_HAS_FSR4 OFF)
if(OU_HAS_FSR)
  add_subdirectory(third_party/fsr4up-vk) # FSR 4.1.2 INT8 as a second upscaler of ou_ffx; sets OU_HAS_FSR4
endif()
# Strand hair shaders (docs/hair/ENGINE_ARCHITECTURE.md §3): src/render/vk/shaders/hair_*.{comp,vert,frag} -> <name>.inc,
# included by VkHair.cpp. Empty while no slice has added one; hair_common.glsl is an include, not a stage.
file(GLOB OU_VK_HAIR_SHADERS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/render/vk/shaders/hair_*.comp
     ${CMAKE_CURRENT_SOURCE_DIR}/src/render/vk/shaders/hair_*.vert ${CMAKE_CURRENT_SOURCE_DIR}/src/render/vk/shaders/hair_*.frag)
file(GLOB OU_VK_HAIR_INCLUDES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/render/vk/shaders/hair_*.glsl)
set(OU_VK_HAIR_SPV)
foreach(src ${OU_VK_HAIR_SHADERS})
  get_filename_component(s ${src} NAME)
  add_custom_command(OUTPUT ${OU_VK_SPV_DIR}/${s}.inc
                     COMMAND ${Vulkan_GLSLC_EXECUTABLE} --target-env=vulkan1.3 -O -mfmt=num -I ${CMAKE_CURRENT_SOURCE_DIR}/src/render/vk/shaders -I ${CMAKE_CURRENT_SOURCE_DIR}/src/render -o ${OU_VK_SPV_DIR}/${s}.inc ${src}
                     DEPENDS ${src} ${OU_VK_HAIR_INCLUDES} ${OU_SUN_GLSL_SRC}
                     COMMENT "glslc ${s}")
  list(APPEND OU_VK_HAIR_SPV ${OU_VK_SPV_DIR}/${s}.inc)
endforeach()
# HairOit hook: the blended fringe's accumulation pass is hair_strands.frag again with -DOU_HAIR_OIT (docs/hair/OIT.md).
set(src ${CMAKE_CURRENT_SOURCE_DIR}/src/render/vk/shaders/hair_strands.frag)
add_custom_command(OUTPUT ${OU_VK_SPV_DIR}/hair_oit_accum.frag.inc
                   COMMAND ${Vulkan_GLSLC_EXECUTABLE} --target-env=vulkan1.3 -O -mfmt=num -DOU_HAIR_OIT -I ${CMAKE_CURRENT_SOURCE_DIR}/src/render/vk/shaders -I ${CMAKE_CURRENT_SOURCE_DIR}/src/render -o ${OU_VK_SPV_DIR}/hair_oit_accum.frag.inc ${src}
                   DEPENDS ${src} ${OU_VK_HAIR_INCLUDES} ${OU_SUN_GLSL_SRC}
                   COMMENT "glslc hair_oit_accum.frag")
list(APPEND OU_VK_HAIR_SPV ${OU_VK_SPV_DIR}/hair_oit_accum.frag.inc)
add_library(ou_render_vk STATIC src/render/vk/VkRenderer.cpp src/render/vk/VkFsr.cpp src/render/vk/VkHair.cpp
            src/render/vk/VkHairRt.cpp src/render/vk/VkHairDeep.cpp src/render/vk/VkCull.cpp ${OU_VK_SPV} ${OU_VK_HAIR_SPV})
target_compile_definitions(ou_render_vk PRIVATE OU_HAS_FSR=$<BOOL:${OU_HAS_FSR}> OU_HAS_FSR4=$<BOOL:${OU_HAS_FSR4}>)
if(OU_HAS_FSR)
  target_link_libraries(ou_render_vk PRIVATE ou_ffx)
endif()
target_include_directories(ou_render_vk PRIVATE ${OU_VK_SPV_DIR})
target_link_libraries(ou_render_vk PUBLIC ou_render_common PRIVATE Vulkan::Vulkan ou_hair) # ou_hair: RefSolver packs the hair uniforms
target_compile_options(ou_render_vk PRIVATE -Wno-missing-field-initializers) # Vk{sType} init idiom

add_executable(ou-viewer src/app/viewer/main.cpp)
target_link_libraries(ou-viewer PRIVATE ou_render_gl ou_render_vk ou_placeholder ou_formats)
add_executable(ou-imgdiff tools/ou-imgdiff/main.cpp)

if(OU_BUILD_TESTS)
  # Absolute per-build XDG dirs for every ctest entry that starts ou-game / ou-viewer / ou-movie without its own: they
  # never read or write the user's saves, config or Vulkan pipeline cache. Appended to each test's ENVIRONMENT below.
  set(OU_TEST_XDG ${CMAKE_BINARY_DIR}/xdg-test)
  file(MAKE_DIRECTORY ${OU_TEST_XDG}/data ${OU_TEST_XDG}/config ${OU_TEST_XDG}/state)
  set(OU_TEST_XDG_ENV XDG_DATA_HOME=${OU_TEST_XDG}/data XDG_CONFIG_HOME=${OU_TEST_XDG}/config XDG_STATE_HOME=${OU_TEST_XDG}/state)
  add_executable(ou_viewer_tests tests/test_viewer.cpp)
  target_link_libraries(ou_viewer_tests PRIVATE ou_placeholder glm::glm GTest::gtest_main)
  gtest_discover_tests(ou_viewer_tests)
  # Opens a real window; exits 77 (skip) when no display is available.
  add_test(NAME viewer_placeholder_screenshot
           COMMAND ou-viewer --renderer opengl --frames 5 --screenshot ${CMAKE_CURRENT_BINARY_DIR}/viewer_placeholder.ppm)
  set_tests_properties(viewer_placeholder_screenshot PROPERTIES SKIP_RETURN_CODE 77)
  # Same, Vulkan backend; exits 77 (skip) without a display or a usable Vulkan 1.3 device.
  add_test(NAME viewer_vulkan_placeholder_screenshot
           COMMAND ou-viewer --renderer vulkan --frames 5 --screenshot ${CMAKE_CURRENT_BINARY_DIR}/viewer_vulkan_placeholder.ppm)
  # GL vs Vulkan placeholder frames without overlay must be near-identical (mean |diff| <= 2/255).
  set(_v $<TARGET_FILE:ou-viewer>)
  set(_d ${CMAKE_CURRENT_BINARY_DIR})
  add_test(NAME viewer_vulkan_matches_gl
           COMMAND sh -ec "\"${_v}\" --renderer opengl --preset original --no-overlay --frames 3 --screenshot ${_d}/cmp_gl.ppm; \"${_v}\" --renderer vulkan --preset original --no-overlay --frames 3 --screenshot ${_d}/cmp_vk.ppm; \"$<TARGET_FILE:ou-imgdiff>\" ${_d}/cmp_gl.ppm ${_d}/cmp_vk.ppm 2")
  # Same with the Enhanced preset (4x MSAA + sun shadow map) plus FXAA and HDR tonemap; RT off (GL can't trace), AO off
  # (each backend's AO accumulates temporally; 3 frames compare the backends, not AO convergence).
  add_test(NAME viewer_vulkan_matches_gl_enhanced
           COMMAND sh -ec "\"${_v}\" --renderer opengl --no-overlay --frames 3 --preset enhanced --rt off --ao off --fxaa on --hdr on --screenshot ${_d}/cmp_gl_enh.ppm; \"${_v}\" --renderer vulkan --no-overlay --frames 3 --preset enhanced --rt off --ao off --fxaa on --hdr on --screenshot ${_d}/cmp_vk_enh.ppm; \"$<TARGET_FILE:ou-imgdiff>\" ${_d}/cmp_gl_enh.ppm ${_d}/cmp_vk_enh.ppm 2")
  # The optional AgX tone mapping (shaders/tonemap.glsl) matches between the backends too.
  add_test(NAME viewer_vulkan_matches_gl_agx
           COMMAND sh -ec "\"${_v}\" --renderer opengl --no-overlay --frames 3 --ao off --tonemap agx --screenshot ${_d}/cmp_gl_agx.ppm; \"${_v}\" --renderer vulkan --no-overlay --frames 3 --ao off --tonemap agx --screenshot ${_d}/cmp_vk_agx.ppm; \"$<TARGET_FILE:ou-imgdiff>\" ${_d}/cmp_gl_agx.ppm ${_d}/cmp_vk_agx.ppm 2")
  add_executable(ou_vk_tests tests/test_vk_renderer.cpp)
  target_link_libraries(ou_vk_tests PRIVATE ou_render_vk ou_placeholder GTest::gtest_main)
  # Mesa RADV leaks 256 bytes per process (see tests/lsan_vulkan.supp).
  set(OU_VK_TEST_ENV "LSAN_OPTIONS=fast_unwind_on_malloc=0:suppressions=${CMAKE_CURRENT_SOURCE_DIR}/tests/lsan_vulkan.supp")
  gtest_discover_tests(ou_vk_tests PROPERTIES ENVIRONMENT "${OU_VK_TEST_ENV}")
  set_tests_properties(viewer_vulkan_placeholder_screenshot viewer_vulkan_matches_gl viewer_vulkan_matches_gl_enhanced viewer_vulkan_matches_gl_agx PROPERTIES
                       SKIP_RETURN_CODE 77 ENVIRONMENT "${OU_VK_TEST_ENV}")
  add_executable(ou_anti_lag_tests tests/test_anti_lag.cpp) # marker sequencing vs. Mesa's anti-lag layer; no GPU
  target_link_libraries(ou_anti_lag_tests PRIVATE ou_render_common GTest::gtest_main)
  gtest_discover_tests(ou_anti_lag_tests)
  add_executable(ou_shader_tests tests/test_shaders.cpp)
  target_link_libraries(ou_shader_tests PRIVATE ou_render_common GTest::gtest_main)
  gtest_discover_tests(ou_shader_tests DISCOVERY_TIMEOUT 30 PROPERTIES TIMEOUT 1200) # every-shader sweep: ~570 s under ASan
endif()

# ---- strand hair GPU parity (docs/hair/GPU_SIMULATION.md); shaders come from the OU_VK_HAIR_SPV glob above ----
if(OU_BUILD_TESTS)
  # hair_sim.comp vs RefSolver on the GPU (compute only, no window); exits 77 without a Vulkan 1.3 device.
  add_executable(ou_hair_gpu_parity tests/hair_gpu_parity.cpp ${OU_VK_HAIR_SPV})
  target_include_directories(ou_hair_gpu_parity PRIVATE tests ${OU_VK_SPV_DIR})
  target_link_libraries(ou_hair_gpu_parity PRIVATE ou_hair Vulkan::Vulkan)
  target_compile_options(ou_hair_gpu_parity PRIVATE -Wno-missing-field-initializers)
  add_test(NAME hair_gpu_parity COMMAND ou_hair_gpu_parity)
  set_tests_properties(hair_gpu_parity PROPERTIES SKIP_RETURN_CODE 77 LABELS hair ENVIRONMENT "${OU_VK_TEST_ENV}")
endif()

# ---- ou_anim: skeletons, animation clips, pose sampling, CPU skinning (docs/formats/ANIMATION.md) ----
add_library(ou_anim STATIC src/anim/Anim.cpp src/anim/Blend.cpp src/anim/Hair.cpp src/anim/Ik.cpp)
target_include_directories(ou_anim PUBLIC src)
target_link_libraries(ou_anim PUBLIC ou_cdc glm::glm)
if(OU_BUILD_TESTS)
  add_executable(ou_anim_tests tests/test_anim.cpp)
  target_link_libraries(ou_anim_tests PRIVATE ou_anim ou_formats GTest::gtest_main)
  gtest_discover_tests(ou_anim_tests)
endif()

# ---- ou_fx: original particle effects (GenericFXObject), deterministic sim, sprites (docs/formats/EFFECTS.md) ----
add_library(ou_fx STATIC src/fx/Fx.cpp src/fx/Weather.cpp src/fx/Breath.cpp src/fx/Precip.cpp)
target_link_libraries(ou_fx PUBLIC ou_formats ou_physics glm::glm)
if(OU_BUILD_TESTS)
  add_executable(ou_fx_tests tests/test_fx.cpp)
  target_link_libraries(ou_fx_tests PRIVATE ou_fx ou_formats GTest::gtest_main)
  gtest_discover_tests(ou_fx_tests DISCOVERY_TIMEOUT 30)
endif()

# ---- ou_formats: PCD9 textures, render models, terrain -> ou::scene; ou-asset CLI ----------
add_library(ou_formats STATIC src/formats/Texture.cpp src/formats/Model.cpp src/formats/Scene.cpp src/formats/Level.cpp
            src/formats/Shader.cpp src/formats/ShaderEval.cpp src/formats/Uber.cpp src/formats/AnimGraph.cpp src/formats/Births.cpp)
target_link_libraries(ou_formats PUBLIC ou_cdc ou_anim)
add_executable(ou-asset tools/ou-asset/main.cpp)
target_link_libraries(ou-asset PRIVATE ou_formats ou_physics)
if(OU_BUILD_TESTS)
  add_executable(ou_formats_tests tests/test_formats.cpp)
  target_link_libraries(ou_formats_tests PRIVATE ou_formats GTest::gtest_main)
  gtest_discover_tests(ou_formats_tests)
endif()

# ---- ou_collision: unit collision meshes + markup, BVH, queries ---------------------------
add_library(ou_collision STATIC src/collision/Collision.cpp src/collision/LevelCollision.cpp)
target_link_libraries(ou_collision PUBLIC ou_cdc glm::glm)
target_link_libraries(ou-viewer PRIVATE ou_collision)
if(OU_BUILD_TESTS)
  add_executable(ou_collision_tests tests/test_collision.cpp)
  target_link_libraries(ou_collision_tests PRIVATE ou_collision ou_formats GTest::gtest_main)
  gtest_discover_tests(ou_collision_tests DISCOVERY_TIMEOUT 30)
endif()

# ---- ou_physics: object collision primitives; rigid bodies, joints, loose bodies on Jolt (docs/formats/PHYSICS.md) ----
# Jolt Physics 5.6.0 (MIT, third_party/jolt/LICENSE), fetched once into the build tree (as DXC: _deps keeps it, so a
# reconfigure or rebuild is offline). Deterministic float math, no AVX (the AppImage runs on any x86-64-v2 CPU), no
# samples/tests/GPU compute. Linked PRIVATE: only Physics.cpp sees Jolt headers and flags.
include(FetchContent)
foreach(v USE_AVX USE_AVX2 USE_AVX512 USE_LZCNT USE_TZCNT USE_F16C USE_FMADD ENABLE_ALL_WARNINGS OVERRIDE_CXX_FLAGS
          GENERATE_DEBUG_SYMBOLS DEBUG_RENDERER_IN_DEBUG_AND_RELEASE PROFILER_IN_DEBUG_AND_RELEASE
          ENABLE_OBJECT_STREAM ENABLE_INSTALL JPH_USE_DX12 JPH_USE_VK JPH_USE_MTL JPH_USE_CPU_COMPUTE
          FLOATING_POINT_EXCEPTIONS_ENABLED)
  set(${v} OFF)
endforeach()
set(CROSS_PLATFORM_DETERMINISTIC ON)
# Jolt's Build/ resets CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE from its own option: follow OU_LTO (Release only).
set(INTERPROCEDURAL_OPTIMIZATION OFF)
if(OU_IPO_OK)
  set(INTERPROCEDURAL_OPTIMIZATION ON)
endif()
set(CPP_RTTI_ENABLED ON) # our code (and UBSan's vptr checks) subclasses / inspects Jolt types
FetchContent_Declare(ou_jolt
  URL https://github.com/jrouwe/JoltPhysics/archive/refs/tags/v5.6.0.tar.gz
  URL_HASH SHA256=6e069ee0172478cc78182047aac87e5310ba14a67a53348ae14cc37801fd3f8e
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
  SOURCE_SUBDIR Build)
FetchContent_MakeAvailable(ou_jolt)
add_library(ou_physics STATIC src/physics/Physics.cpp)
target_link_libraries(ou_physics PUBLIC ou_collision ou_formats glm::glm PRIVATE Jolt)
if(OU_BUILD_TESTS)
  add_executable(ou_physics_tests tests/test_physics.cpp)
  target_link_libraries(ou_physics_tests PRIVATE ou_physics GTest::gtest_main)
  gtest_discover_tests(ou_physics_tests DISCOVERY_TIMEOUT 30)
endif()

# ---- ou_audio: IMA ADPCM, FSB4, Wave sections, .mul streams; SDL3 mixer; ou-audio CLI (docs/formats/AUDIO.md) ----
add_library(ou_audio STATIC src/audio/Audio.cpp src/audio/Dsp.cpp src/audio/Mixer.cpp src/audio/Mus.cpp src/audio/MusicPlayer.cpp src/audio/SoundPlex.cpp)
target_link_libraries(ou_audio PUBLIC ou_cdc glm::glm PRIVATE SDL3::SDL3)
add_executable(ou-audio tools/ou-audio/main.cpp)
target_link_libraries(ou-audio PRIVATE ou_audio SDL3::SDL3)
# tools/re/chapter_data.py input (docs/CHECKPOINTS.md): checkpoints, help conditions and help lines from the game files
add_executable(ou-chapter-data tools/re/chapter_data_dump.cpp)
target_link_libraries(ou-chapter-data PRIVATE ou_audio ou_formats SDL3::SDL3)
# Lara movement-voice audit (docs/formats/AUDIO.md §9.16): every Lara anim-event sound -> DTP -> Wave -> rate / channels / length, per outfit
add_executable(ou-lara-voice tools/re/lara_voice_dump.cpp)
target_link_libraries(ou-lara-voice PRIVATE ou_audio ou_fx ou_formats SDL3::SDL3)
# Lara hair reference dump (docs/hair/LARA_GROOM.md): hair submeshes, skin influences, cloth chains, textures per outfit
add_executable(ou-lara-hair tools/hair/lara_hair_dump.cpp)
target_link_libraries(ou-lara-hair PRIVATE ou_formats ou_cine nlohmann_json::nlohmann_json)
# ---- ou_hair (groom slice): hair::Groom asset, skeletal binding, Lara groom generator; ou-hair-groom CLI (docs/hair/ASSET_PIPELINE.md) ----
# assets/hair/lara_groom.json (authored parameters, our own data) is embedded; copy-if-different keeps rebuilds incremental.
file(READ ${CMAKE_SOURCE_DIR}/assets/hair/lara_groom.json OU_HAIR_PARAMS HEX)
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," OU_HAIR_PARAMS "${OU_HAIR_PARAMS}")
file(WRITE ${CMAKE_BINARY_DIR}/gen/hair/lara_groom_params.inc.tmp "${OU_HAIR_PARAMS}\n")
configure_file(${CMAKE_BINARY_DIR}/gen/hair/lara_groom_params.inc.tmp ${CMAKE_BINARY_DIR}/gen/hair/lara_groom_params.inc COPYONLY)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS assets/hair/lara_groom.json)
# HairBraid hook: assets/hair/lara_braid.json (the braid hair style's authored parameters, docs/hair/BRAID.md), embedded the same way.
file(READ ${CMAKE_SOURCE_DIR}/assets/hair/lara_braid.json OU_HAIR_BRAID_PARAMS HEX)
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," OU_HAIR_BRAID_PARAMS "${OU_HAIR_BRAID_PARAMS}")
file(WRITE ${CMAKE_BINARY_DIR}/gen/hair/lara_braid_params.inc.tmp "${OU_HAIR_BRAID_PARAMS}\n")
configure_file(${CMAKE_BINARY_DIR}/gen/hair/lara_braid_params.inc.tmp ${CMAKE_BINARY_DIR}/gen/hair/lara_braid_params.inc COPYONLY)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS assets/hair/lara_braid.json)
add_executable(ou-hair-groom tools/hair/ou-hair-groom/main.cpp)
target_link_libraries(ou-hair-groom PRIVATE ou_hair ZLIB::ZLIB)
if(OU_BUILD_TESTS)
  add_executable(ou_audio_tests tests/test_audio.cpp)
  target_link_libraries(ou_audio_tests PRIVATE ou_audio SDL3::SDL3 GTest::gtest_main)
  gtest_discover_tests(ou_audio_tests DISCOVERY_TIMEOUT 30)
endif()

# ---- ou-import: read-only installation importer ----------------------------------------
find_package(OpenSSL REQUIRED)
find_package(nlohmann_json REQUIRED CONFIG)
add_library(ou_importer STATIC src/importer/Importer.cpp)
target_include_directories(ou_importer PUBLIC src)
target_compile_definitions(ou_importer PRIVATE OU_VERSION="${PROJECT_VERSION}")
target_link_libraries(ou_importer PUBLIC ou_cdc nlohmann_json::nlohmann_json PRIVATE OpenSSL::Crypto)
add_executable(ou-import tools/ou-import/main.cpp)
target_link_libraries(ou-import PRIVATE ou_importer)
if(OU_BUILD_TESTS)
  add_executable(ou_importer_tests tests/test_importer.cpp)
  target_link_libraries(ou_importer_tests PRIVATE ou_importer GTest::gtest_main)
  gtest_discover_tests(ou_importer_tests)
endif()

# ---- shared config, signed updater, ou-sign, Qt launcher (docs/LAUNCHER.md, docs/UPDATES.md) ----
pkg_check_modules(SODIUM REQUIRED IMPORTED_TARGET libsodium)
find_package(CURL REQUIRED)
add_library(ou_config STATIC src/config/Config.cpp)
target_include_directories(ou_config PUBLIC src)
target_link_libraries(ou_config PUBLIC nlohmann_json::nlohmann_json)
# ---- ou_hair: strand hair, CPU side (docs/hair/ENGINE_ARCHITECTURE.md §2.2): renderer contract, controller, legacy hair ----
set(OU_HAIR_SOURCES src/hair/HairTypes.hpp src/hair/Controller.cpp src/hair/Legacy.cpp
    src/hair/Groom.cpp src/hair/Binding.cpp src/hair/LaraGroom.cpp src/hair/RefSolver.cpp
    src/hair/LaraBraid.cpp) # HairBraid hook
add_library(ou_hair STATIC ${OU_HAIR_SOURCES})
target_include_directories(ou_hair PUBLIC src PRIVATE ${CMAKE_BINARY_DIR}/gen third_party/tressfx)
target_link_libraries(ou_hair PUBLIC ou_config ou_formats ou_anim glm::glm PRIVATE nlohmann_json::nlohmann_json)
if(OU_BUILD_TESTS)
  # tests/test_hair.cpp (config + legacy) and every slice's tests/test_hair_*.cpp (groom, solver); game-data tests skip
  # without OU_GAME_DIR.
  file(GLOB OU_HAIR_TESTS CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/tests/test_hair_*.cpp)
  add_executable(ou_hair_tests tests/test_hair.cpp ${OU_HAIR_TESTS})
  target_include_directories(ou_hair_tests PRIVATE tests)
  target_link_libraries(ou_hair_tests PRIVATE ou_hair GTest::gtest_main)
  gtest_discover_tests(ou_hair_tests DISCOVERY_TIMEOUT 30)
endif()
# ---- ou_input: control binding names <-> SDL3 devices, device state from events, recordings (ou-game, launcher) ----
add_library(ou_input STATIC src/platform/Input.cpp)
target_link_libraries(ou_input PUBLIC ou_config SDL3::SDL3)
target_link_libraries(ou-viewer PRIVATE ou_config)

# Release public key (hex). Default: packaging/release-pubkey.hex; empty = updates unavailable.
set(OU_UPDATE_PUBLIC_KEY "" CACHE STRING "Ed25519 update public key (64 hex chars)")
set(_ou_pubkey "${OU_UPDATE_PUBLIC_KEY}")
if(NOT _ou_pubkey AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/packaging/release-pubkey.hex)
  file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/packaging/release-pubkey.hex _ou_pubkey LIMIT_COUNT 1)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS packaging/release-pubkey.hex)
endif()
add_library(ou_update STATIC src/update/Update.cpp)
target_include_directories(ou_update PUBLIC src)
target_link_libraries(ou_update PUBLIC nlohmann_json::nlohmann_json PRIVATE PkgConfig::SODIUM CURL::libcurl)
if(_ou_pubkey)
  target_compile_definitions(ou_update PRIVATE OU_UPDATE_PUBLIC_KEY="${_ou_pubkey}")
endif()
add_executable(ou-sign tools/ou-sign/main.cpp)
target_link_libraries(ou-sign PRIVATE ou_update ou_config PkgConfig::SODIUM)
if(OU_BUILD_TESTS)
  add_executable(ou_update_tests tests/test_update.cpp)
  target_link_libraries(ou_update_tests PRIVATE ou_update ou_config PkgConfig::SODIUM GTest::gtest_main)
  gtest_discover_tests(ou_update_tests)
endif()

find_package(Qt6 6.5 COMPONENTS Widgets Concurrent)
if(Qt6_FOUND)
  add_executable(ou-launcher src/launcher/main.cpp)
  target_compile_definitions(ou-launcher PRIVATE OU_VERSION="${PROJECT_VERSION}")
  target_link_libraries(ou-launcher PRIVATE ou_config ou_input ou_update ou_importer ou_locale SDL3::SDL3 Qt6::Widgets Qt6::Concurrent)
  if(OU_BUILD_TESTS)
    add_test(NAME launcher_self_test COMMAND ou-launcher --self-test --config ${CMAKE_CURRENT_BINARY_DIR}/launcher-test-config.json)
    set_tests_properties(launcher_self_test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;OU_DISABLE_UPDATES=1")
    # Every launcher page driven through its widgets, offscreen (tests/test_launcher_gui.cpp; real scan with OU_GAME_DIR).
    add_executable(launcher_gui_tests tests/test_launcher_gui.cpp)
    set_target_properties(launcher_gui_tests PROPERTIES AUTOMOC ON)
    target_compile_definitions(launcher_gui_tests PRIVATE OU_VERSION="${PROJECT_VERSION}")
    target_link_libraries(launcher_gui_tests PRIVATE ou_config ou_input ou_update ou_importer ou_locale SDL3::SDL3
                          Qt6::Widgets Qt6::Concurrent PkgConfig::SODIUM GTest::gtest)
    gtest_discover_tests(launcher_gui_tests DISCOVERY_TIMEOUT 30 PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
  endif()
else()
  message(STATUS "Qt6 Widgets not found: ou-launcher not built")
endif()

# ---- ou_locale (locals.bin, .sch, cinstream subtitles), ou_video (Bink via libav), ou-movie, ou-text ----
# docs/formats/TEXT.md, docs/formats/VIDEO.md
add_library(ou_locale STATIC src/locale/Locale.cpp)
target_link_libraries(ou_locale PUBLIC ou_cdc)
add_executable(ou-text tools/ou-text/main.cpp)
target_link_libraries(ou-text PRIVATE ou_locale ou_cine)
pkg_check_modules(LIBAV REQUIRED IMPORTED_TARGET libavformat libavcodec libswscale libswresample libavutil)
add_library(ou_video STATIC src/video/Movie.cpp src/video/Player.cpp)
target_link_libraries(ou_video PUBLIC ou_locale SDL3::SDL3 PRIVATE ou_ui PkgConfig::LIBAV) # ou_ui: subtitles in the game font
add_executable(ou-movie tools/ou-movie/main.cpp)
target_link_libraries(ou-movie PRIVATE ou_video ou_ui)
install(TARGETS ou-movie ou-text)
if(OU_BUILD_TESTS)
  add_executable(ou_locale_tests tests/test_locale.cpp)
  target_link_libraries(ou_locale_tests PRIVATE ou_locale ou_video GTest::gtest_main)
  gtest_discover_tests(ou_locale_tests DISCOVERY_TIMEOUT 30)
  # Plays 30 frames of intro.bik into a window and writes a PPM; 77 = skipped (no OU_GAME_DIR or display).
  add_test(NAME movie_intro_screenshot
           COMMAND sh -c "[ -n \"$OU_GAME_DIR\" ] || exit 77; exec \"$<TARGET_FILE:ou-movie>\" \"$OU_GAME_DIR/Movies/intro.bik\" --frames 30 --screenshot ${CMAKE_CURRENT_BINARY_DIR}/movie_intro.ppm")
  # SDL_Renderer may pick its Vulkan backend: same RADV leak as the Vulkan tests.
  set_tests_properties(movie_intro_screenshot PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT
                       "LSAN_OPTIONS=fast_unwind_on_malloc=0:suppressions=${CMAKE_CURRENT_SOURCE_DIR}/tests/lsan_vulkan.supp")
endif()

# ---- ou_script: script types, trigger volumes/planes, switches, doors, blocks (docs/formats/SCRIPTS.md) ----
add_library(ou_script STATIC src/script/Script.cpp src/script/Vm.cpp)
target_link_libraries(ou_script PUBLIC ou_formats ou_anim ou_collision glm::glm nlohmann_json::nlohmann_json)
if(OU_BUILD_TESTS)
  add_executable(ou_script_tests tests/test_script.cpp)
  target_link_libraries(ou_script_tests PRIVATE ou_script GTest::gtest_main)
  gtest_discover_tests(ou_script_tests DISCOVERY_TIMEOUT 30)
endif()

# ---- ou_cine: in-engine cutscene streams (cinstream .mul), camera/actor playback (docs/formats/CINEMATICS.md) ----
add_library(ou_cine STATIC src/cine/Cine.cpp src/cine/ChainCloth.cpp src/cine/Dump.cpp src/cine/Inventory.cpp)
target_link_libraries(ou_cine PUBLIC ou_script ou_locale ou_physics glm::glm)
if(OU_BUILD_TESTS)
  # + the cutscene inspector (app/game/CineInspect.cpp, ou-game F9): its keys on a synthetic stream (SDL for the event struct only)
  add_executable(ou_cine_tests tests/test_cine.cpp src/app/game/CineInspect.cpp)
  target_link_libraries(ou_cine_tests PRIVATE ou_cine SDL3::SDL3 nlohmann_json::nlohmann_json GTest::gtest_main)
  target_compile_definitions(ou_cine_tests PRIVATE OU_SOURCE_DIR="${CMAKE_SOURCE_DIR}") # docs/formats/cinematics/*.tsv, tests/data/cine/*.json
  gtest_discover_tests(ou_cine_tests DISCOVERY_TIMEOUT 30)
endif()

# ---- ou_game: world, Lara controller, follow camera, input (docs/GAMEPLAY.md); ou-game ----------
add_library(ou_game STATIC src/game/Player.cpp src/game/World.cpp src/game/Input.cpp src/game/Stream.cpp src/game/Combat.cpp src/game/Ik.cpp src/game/Aim.cpp
  src/game/Water.cpp src/game/Climb.cpp src/game/Grapple.cpp src/game/Traverse.cpp src/game/WallJump.cpp src/game/ai/Enemy.cpp src/game/ai/EnemyData.cpp src/game/ai/Nav.cpp src/game/Progress.cpp
  src/game/Vehicle.cpp src/game/Boat.cpp src/game/Weather.cpp src/game/Gadgets.cpp src/game/Camera.cpp src/game/Bend.cpp src/game/Feedback.cpp
  src/game/Melee.cpp src/game/Chart.cpp src/game/ChartShadow.cpp src/game/chart/Families.cpp src/game/chart/Generic.cpp
  src/game/chart/Ground.cpp src/game/chart/Ledge.cpp src/game/chart/Climb.cpp)
target_sources(ou_game PRIVATE src/game/chart/Jump.cpp) # chart group J (jump / air)
target_link_libraries(ou_game PUBLIC ou_collision ou_anim ou_formats ou_script ou_cine ou_input glm::glm PRIVATE SDL3::SDL3)
# ---- ou_save: save games, atomic slots (docs/SAVES.md) ----
add_library(ou_save STATIC src/save/Save.cpp)
target_include_directories(ou_save PUBLIC src)
target_link_libraries(ou_save PUBLIC ou_game nlohmann_json::nlohmann_json PRIVATE ou_config ZLIB::ZLIB)
# ou_game's object collision + physics doors (src/game/Objects.cpp, src/physics)
target_sources(ou_game PRIVATE src/game/Objects.cpp src/game/Breakables.cpp src/game/Hazards.cpp)
target_link_libraries(ou_game PUBLIC ou_physics)
# ---- ou_ui: menus, PDA page, HUD as renderer-agnostic quads (docs/GAMEPLAY.md "Menus") ----
add_library(ou_ui STATIC src/ui/Ui.cpp src/ui/Hud.cpp src/ui/Art.cpp src/ui/Pda.cpp)
target_link_libraries(ou_ui PUBLIC ou_render_common ou_locale ou_formats)
# ou-asset inspection subcommands (collision, script, cine, font; docs/formats/*.md "Tools").
target_link_libraries(ou-asset PRIVATE ou_collision ou_cine ou_ui)
add_executable(ou-game src/app/game/main.cpp src/app/game/Autopilot.cpp src/app/game/SelfTest.cpp src/app/game/Cinematic.cpp src/app/game/CineInspect.cpp src/app/game/Sound.cpp
               src/app/game/HairTest.cpp src/app/game/TestSuite.cpp src/app/game/PuzzleInspect.cpp)
# Bundle the same input scenarios in installed and development builds, even without CTest.
file(GLOB OU_SELF_TESTS CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/tests/selftests/*.json)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${OU_SELF_TESTS})
# Run the joined recording as one case, not separate chapter starts. Keep Python
# build-time only; builds without the optional interpreter still bundle individual legs.
find_program(OU_PYTHON3 python3)
if(OU_PYTHON3)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    tools/puzzle-campaign.py tests/routes/avalon_exit.json tests/routes/shelf_swim.json tests/routes/niflheim.json
    tests/routes/chapel_opposite.json
    tests/selftests/ch04_gate_room.json tests/selftests/ch04_column_hall_perches.json
    tests/selftests/ch04_kraken_swing.json tests/routes/norse_connection.json tests/routes/bhogavati.json
    tests/routes/mexico_approaches.json tests/routes/spiral_fall.json tests/routes/valhalla_vaults.json
    tests/routes/xibalba_retry.json tests/routes/pool_chin.json tests/routes/valgrind_reveal.json
    tests/selftests/ch16_tunnel_door.json tests/routes/helheim_retry.json
    tests/selftests/ch18_container_climb.json tests/routes/andaman.json tests/selftests/ch12_trailstart_ride_in.json)
  # Joined recordings replace their opening legs under the same suite and CTest names.
  list(REMOVE_ITEM OU_SELF_TESTS "${CMAKE_SOURCE_DIR}/tests/selftests/ch07_thailand_route.json"
                                 "${CMAKE_SOURCE_DIR}/tests/selftests/ch11_crypt_to_chapel.json"
                                 "${CMAKE_SOURCE_DIR}/tests/selftests/ch16_tunnel_door.json"
                                 "${CMAKE_SOURCE_DIR}/tests/selftests/ch18_container_climb.json")
  foreach(route IN ITEMS campaign_yacht ch02_avalon_shelf_swim_recovery
                         ch03_west_walkway ch03_southern_return ch07_thailand_route
                         ch11_crypt_to_chapel ch11_chapel_opposite_first
                         ch13_calendar_retry ch15_lower_chin ch16_tunnel_door ch16_spiral_recovery
                         ch16_reveal_recovery ch17_timed_vaults ch18_container_climb ch18_wall_kicks
                         ch19_relic_death_to_portal)
    set(ou_campaign "${CMAKE_CURRENT_BINARY_DIR}/${route}.json")
    execute_process(COMMAND "${OU_PYTHON3}" "${CMAKE_SOURCE_DIR}/tools/puzzle-campaign.py" "${route}"
                    OUTPUT_FILE "${ou_campaign}" COMMAND_ERROR_IS_FATAL ANY)
    list(APPEND OU_SELF_TESTS "${ou_campaign}")
    list(APPEND ou_joined_tests game_selftest_${route})
  endforeach()
else()
  message(WARNING "Python 3 missing: the joined campaign recording will not be bundled")
endif()
set(ou_scenarios "")
foreach(scenario IN LISTS OU_SELF_TESTS)
  get_filename_component(name ${scenario} NAME_WE)
  file(READ "${scenario}" contents)
  string(APPEND ou_scenarios "{\"${name}\", R\"ou_scenario(${contents})ou_scenario\"},\n")
endforeach()
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/Scenarios.inc" CONTENT "${ou_scenarios}")
target_include_directories(ou-game PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(ou-game PRIVATE ou_game ou_save ou_ui ou_render_gl ou_render_vk ou_config ou_video ou_audio ou_fx ou_hair)
if(OU_BUILD_TESTS)
  add_executable(ou_game_tests tests/test_puzzle_scripts.cpp tests/test_game.cpp tests/test_combat.cpp tests/test_feedback.cpp tests/test_selftest.cpp tests/test_climb_traversal.cpp tests/test_climb_framerate.cpp tests/test_ledge_hang.cpp
                 src/app/game/SelfTest.cpp src/app/game/Autopilot.cpp src/app/game/PuzzleInspect.cpp)
  target_link_libraries(ou_game_tests PRIVATE ou_game GTest::gtest_main)
  target_compile_definitions(ou_game_tests PRIVATE OU_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
  gtest_discover_tests(ou_game_tests DISCOVERY_TIMEOUT 30)
  # Lara's state chart runtime (src/game/Chart.cpp; docs/re/PLAYER_CHART.md "Runtime"): loader counts and evaluation
  # order on lara.drm (OU_GAME_DIR), runtime semantics on synthetic charts.
  add_executable(ou_chart_tests tests/test_chart.cpp tests/test_chart_ground.cpp tests/test_chart_ledge.cpp tests/test_chart_cd.cpp)
  target_link_libraries(ou_chart_tests PRIVATE ou_game GTest::gtest_main)
  target_sources(ou_chart_tests PRIVATE tests/test_chart_jump.cpp) # chart group J
  gtest_discover_tests(ou_chart_tests DISCOVERY_TIMEOUT 30)
  # The ballcourt lever replay at 30 Hz and 240 Hz render rates (360 ticks each, both processes at once) must end on the
  # same simulated state (docs/GAMEPLAY.md "Timing"); --draw-last paces frames and ticks at the render rate but draws only
  # the final frame, so it fits Debug+ASan (tools/release.sh). 77 = skipped (no OU_GAME_DIR or display).
  add_test(NAME game_render_rate_smoke COMMAND sh -c [=[
    [ -n "$OU_GAME_DIR" ] && [ -n "$DISPLAY$WAYLAND_DISPLAY" ] || exit 77
    game=$0 replay=$1 out=$(mktemp -d) || exit 1
    trap 'rm -rf "$out"' EXIT
    run() { "$game" --game-dir "$OU_GAME_DIR" --renderer opengl --level 'pc-w\l4_ballcourt.drm' --spawn -20066,14150,3540,0 \
              --input-script "$replay" --no-audio --no-movies --no-overlay --draw-last --width 160 --height 120 \
              --render-hz "$1" --frames "$2" > "$out/$1" 2>&1 || { tail -30 "$out/$1"; exit 1; }; }
    run 30 180
    run 240 1440
    # CTest logs this command too. Keep the diagnostic text out of the command header.
    grep -E 'runtime[[:blank:]]+error:|ERROR: (Address|Leak)Sanitizer' "$out/30" "$out/240" && exit 1
    a=$(grep 'final tick' "$out/30") b=$(grep 'final tick' "$out/240"); echo "30 Hz:  $a"; echo "240 Hz: $b"
    [ -n "$a" ] && [ "$a" = "$b" ]]=] $<TARGET_FILE:ou-game> ${CMAKE_SOURCE_DIR}/tests/replays/ballcourt_door_lever.txt)
  set_tests_properties(game_render_rate_smoke PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
  # Recorded device sessions through ou-game's own input path (--replay-input, docs/GAMEPLAY.md "Recorded input"): the
  # ballcourt lever replay as keyboard + mouse events and as gamepad events with a hotplug, each after a trip through the
  # pause menu, must end where the scripted actions do (keyboard within 5 units, the stick within 60).
  add_test(NAME game_input_replay_smoke COMMAND sh -c [=[
    [ -n "$OU_GAME_DIR" ] && [ -n "$DISPLAY$WAYLAND_DISPLAY" ] || exit 77
    game=$0 dir=$1 out=$(mktemp -d) || exit 1
    trap 'rm -rf "$out"' EXIT
    run() { "$game" --game-dir "$OU_GAME_DIR" --renderer opengl --level 'pc-w\l4_ballcourt.drm' --spawn -20066,14150,3540,0 \
              "$@" --no-audio --no-movies --no-overlay --draw-last --width 160 --height 120 --frames 360 2>&1; }
    # Three simultaneous ASan instances exceed the 8 GiB test budget.
    run --input-script "$dir/ballcourt_door_lever.txt" > "$out/script" || { cat "$out/script"; exit 1; }
    run --replay-input "$dir/ballcourt_door_lever_keyboard.events" > "$out/keyboard" || { cat "$out/keyboard"; exit 1; }
    run --replay-input "$dir/ballcourt_door_lever_gamepad.events" > "$out/gamepad" || { cat "$out/gamepad"; exit 1; }
    grep -E 'runtime[[:blank:]]+error:|ERROR: (Address|Leak)Sanitizer' "$out/script" "$out/keyboard" "$out/gamepad" && exit 1
    pos() { grep 'final tick' "$out/$1" | sed 's/.* pos \([^ ]*\) \([^ ]*\) \([^ ]*\) .*/\1 \2 \3/'; }
    near() { echo "$(pos script) $(pos $1) $2" | awk '{ d = 0; for (i = 1; i <= 3; ++i) { e = $i - $(i + 3); d += e * e }
                                                       exit !(NF == 7 && d <= $7 * $7) }'; }
    for f in script keyboard gamepad; do echo "$f: $(grep 'final tick' "$out/$f")"; done
    grep -E 'gamepad|menu action' "$out/gamepad"
    ok=1
    near keyboard 5 || { echo "keyboard replay ended elsewhere"; ok=0; }
    near gamepad 60 || { echo "gamepad replay ended elsewhere"; ok=0; }
    grep -q 'tick 8 gamepad none' "$out/gamepad" && grep -q 'tick 9 gamepad ' "$out/gamepad" || { echo "no hotplug"; ok=0; }
    [ $ok = 1 ]]=] $<TARGET_FILE:ou-game> ${CMAKE_SOURCE_DIR}/tests/replays)
  set_tests_properties(game_input_replay_smoke PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
  # Puzzle replays (docs/GAMEPLAY.md "Receptacle replays"): from a spawn near the puzzle, input scripts recorded by
  # ou-game --autopilot pick a portable up, carry it to its receptacle and set it in (or pull it out, press a plate);
  # each run must end on the patterns given: the "portables held N inserted P>R" exit line, Lara's state, and the
  # downstream reaction tru.exe's scripts define, from --report-objects REPORT (comma-separated uids): "calls TO:VT ..."
  # (script calls to / from them) and "object UID NAME pos .. [graph S] [joint P] [uber S,.. jN X] [in R]" per uid.
  # --no-cinematics: the level-start cinematics still run their events and placement, unshown. 77 = skipped (no
  # OU_GAME_DIR or display).
  function(ou_receptacle_replay name unit spawn frames report)
    add_test(NAME game_replay_${name} COMMAND sh -c [=[
      [ -n "$OU_GAME_DIR" ] && [ -n "$DISPLAY$WAYLAND_DISPLAY" ] || exit 77
      game=$0 script=$1 unit=$2 spawn=$3 frames=$4 report=$5; shift 5
      out=$("$game" --game-dir "$OU_GAME_DIR" --renderer opengl --level "pc-w\\$unit.drm" --spawn "$spawn" --input-script "$script" \
              --no-audio --no-movies --no-cinematics --no-overlay --draw-last --sync-loads --width 160 --height 120 --frames "$frames" \
              --report-objects "$report" 2>&1)
      echo "$out" | grep -E '^ou-game: (final tick|portables held|calls|object)'
      ok=1
      for p; do echo "$out" | grep -Eq -- "$p" || { echo "missing: $p"; ok=0; }; done
      [ $ok = 1 ]]=] $<TARGET_FILE:ou-game> ${CMAKE_SOURCE_DIR}/tests/replays/${name}.txt ${unit} ${spawn} ${frames} ${report} ${ARGN})
    set_tests_properties(game_replay_${name} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
    set_property(TEST game_replay_${name} APPEND PROPERTY ENVIRONMENT ${OU_TEST_XDG_ENV})
  endfunction()
  # Gameplay self-tests (docs/SELFTEST.md): ou-game --self-test tests/selftests/<name>.json enters the scenario's level,
  # runs its steps at fixed 60 Hz ticks and exits 0 only when every step's expectations held against the World's own
  # state; the report goes to <build>/selftest/<name>.report.json. 77 = skipped (no OU_GAME_DIR or display).
  # XDG_DATA_HOME is a fresh <name>.report.json.data: a scenario's save / load input never reaches the user's saves.
  file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/selftest)
  function(ou_self_test name scenario)
    add_test(NAME game_selftest_${name} COMMAND sh -c [=[
      [ -n "$OU_GAME_DIR" ] && [ -n "$DISPLAY$WAYLAND_DISPLAY" ] || exit 77
      rm -rf "$2.data" && mkdir -p "$2.data" || exit 1
      XDG_DATA_HOME="$2.data" "$0" --game-dir "$OU_GAME_DIR" --renderer opengl --self-test "$1" --self-test-report "$2" \
        --no-audio --no-movies --no-overlay --draw-last --sync-loads --width 160 --height 120 2>"$2.log"
      code=$?
      [ $code = 0 ] || grep -E 'self-test|error' "$2.log" | tail -n 40
      exit $code]=] $<TARGET_FILE:ou-game> "${scenario}" ${CMAKE_BINARY_DIR}/selftest/${name}.report.json)
    set_tests_properties(game_selftest_${name} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
  endfunction()
  list(REMOVE_ITEM OU_SELF_TESTS ${CMAKE_SOURCE_DIR}/tests/selftests/engine.json) # drawn, with audio: below
  foreach(scenario ${OU_SELF_TESTS})
    get_filename_component(name ${scenario} NAME_WE)
    ou_self_test(${name} "${scenario}")
  endforeach()
  if(ou_joined_tests)
    # Joined chapter routes can simulate more than 130,000 ticks in one process.
    set_tests_properties(${ou_joined_tests} PROPERTIES TIMEOUT 1200)
  endif()
  # The engine scenario (docs/SELFTEST.md "Engine, HUD, audio"): drawn (no --draw-last) and with sound (SDL's dummy
  # audio driver: a real mixer and device, nothing played), the default graphics (an empty XDG_CONFIG_HOME: no user
  # config) on the GL renderer; its steps check SDL, the renderer, Jolt, the water / AO / RT paths, the HUD and the mixer.
  add_test(NAME game_selftest_engine COMMAND sh -c [=[
    [ -n "$OU_GAME_DIR" ] && [ -n "$DISPLAY$WAYLAND_DISPLAY" ] || exit 77
    rm -rf "$2.data" "$2.config" && mkdir -p "$2.data" "$2.config" || exit 1
    SDL_AUDIO_DRIVER=dummy XDG_DATA_HOME="$2.data" XDG_CONFIG_HOME="$2.config" "$0" --game-dir "$OU_GAME_DIR" --renderer opengl \
      --self-test "$1" --self-test-report "$2" --no-movies --no-overlay --sync-loads --width 320 --height 240 2>"$2.log"
    code=$?
    [ $code = 0 ] || grep -E 'self-test|error' "$2.log" | tail -n 40
    exit $code]=] $<TARGET_FILE:ou-game> ${CMAKE_SOURCE_DIR}/tests/selftests/engine.json ${CMAKE_BINARY_DIR}/selftest/engine.report.json)
  set_tests_properties(game_selftest_engine PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300 LABELS engine)
  # Strand hair (docs/hair/ENGINE_ARCHITECTURE.md §2.9): ou-game --self-test-hair / --benchmark-hair on Vulkan with their
  # own XDG dirs. Run them in a private KWin per the GPU rules. 77 = skipped (no OU_GAME_DIR / display / Vulkan, or the
  # runner not implemented yet). The benchmark carries only the perf label: `ctest -L perf` runs it.
  foreach(kind selftest benchmark)
    set(flag --self-test-hair)
    if(kind STREQUAL benchmark)
      set(flag --benchmark-hair)
    endif()
    add_test(NAME game_hair_${kind} COMMAND sh -c [=[
      [ -n "$OU_GAME_DIR" ] && [ -n "$DISPLAY$WAYLAND_DISPLAY" ] || exit 77
      rm -rf "$2.data" "$2.config" && mkdir -p "$2.data" "$2.config" || exit 1
      SDL_AUDIO_DRIVER=dummy XDG_DATA_HOME="$2.data" XDG_CONFIG_HOME="$2.config" "$0" --game-dir "$OU_GAME_DIR" --renderer vulkan \
        --hair high "$1" "$2" --no-movies --no-overlay 2>"$2.log"
      code=$?
      [ $code = 0 ] || [ $code = 77 ] || tail -n 40 "$2.log"
      exit $code]=] $<TARGET_FILE:ou-game> ${flag} ${CMAKE_BINARY_DIR}/selftest/hair_${kind}.report.json)
  endforeach()
  set_tests_properties(game_hair_selftest PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600 LABELS hair ENVIRONMENT "${OU_VK_TEST_ENV}")
  set_tests_properties(game_hair_benchmark PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 900 LABELS perf ENVIRONMENT "${OU_VK_TEST_ENV}")
  # throne 5891: the weight bears its press plate into "in position" (-150..-90) -> seal 5701 vt 54
  ou_receptacle_replay(traprooms_throne_insert l4_traprooms 7400,-34900,4440,-135 900 5883,5891,5701
                       "portables held 0 inserted .*5883>5891" "calls .* 5701:54( |$)" "object 5891 .* joint -(1[0-4][0-9]|150|9[0-9])\\.[0-9] uber 2 ")
  # lever 7189 inserted (graph 1 -> 0), its multibody 79 watch on the slider (a joint); door 7227 waits for the hang
  ou_receptacle_replay(valaskjalf_pole_lever_insert l5_valaskjalf_entryb 1700,-45719,-2499,180 600 7190,7189,7227
                       "portables held 0 inserted .*7190>7189" "object 7189 .* graph 0 joint ")
  # pole 2967 out of hole 2969: its vt 20(0) runs elevator 2960 vt 54 (graph 0 -> 1) and switch 2961 vt 62
  ou_receptacle_replay(puzzleroom_pole_remove l2_puzzleroom -17500,40565,5540,180 400 2967,2969,2960,2961
                       "portables held 2967 inserted" "state idle" "calls .*2960:54 2961:62" "object 2960 .* graph 1")
  # cog wheel 7312 section 1 takes the gem (0 -> 1)
  ou_receptacle_replay(valgrind_cog_gem_insert l5_valgrind 0,3072,180,180 1500 7498,7312
                       "portables held 0 inserted .*7498>7312" "object 7312 .* uber [0-9]+,1,")
  # pole 6503 into lever 6502 (graph 0 -> 1, the slider watch), push block 6504 under the pole, onto the block (its
  # ledge loop), a jump to the pole: the hang slides the lever to -600 and door 6505 rises (twice the drop)
  ou_receptacle_replay(ballcourt_pole_lever_block l4_ballcourt -20300,14700,3484,-90 7800 6503,6502,6504,6505
                       "portables held 0 inserted .*6503>6502" "object 6502 .* graph 1 joint -(3[5-9][0-9]|[45][0-9]{2}|600)\\."
                       "object 6504 .* pos -20[01][0-9]{2}\\.[0-9] 14[34][0-9]{2}\\." "state polehang"
                       "object 6505 .* body -?0\\.0 -?0\\.0 (7[0-9]{2}|[89][0-9]{2}|1[0-2][0-9]{2})\\.")
  # calendar 6506: a push handle gripped and pushed turns the ring (hinge joint 2), section 1 back to waiting (3)
  ou_receptacle_replay(ballcourt_calendar_handle_turn l4_ballcourt -14240,10200,3700,90 700 6506
                       "object 6506 .* uber [0-9]+,3,.* j2 (0\\.[2-9]|[1-9])")
  # The tomb's full solution by ordinary input (the replay's header): both weights thrown through door 223 from plate
  # 219 (219 vt 54 / 55 -> 223 vt 57 / 58), the roll through it, both put down on plate 222, gate 45's ring grappled
  # and pulled from plate 221: both plates at their pressed joint (-50), locks 69 / 70 out (-1250), the gate pulled
  # open on its hinge (>= 85 degrees; 45 vt 54), the weights lying on plate 222.
  ou_receptacle_replay(baldrs_plates_gate l1_baldrs_tomb -5000,-10000,2560,180 5800 219,221,222,45,223,69,70,218,220
                       "portables held 0" "calls .* 219:54 223:57" "calls .* 219:55 223:58" "calls .* 45:54"
                       "object 221 .* joint -(4[5-9]|50)\\.[0-9]" "object 222 .* joint -(4[5-9]|50)\\.[0-9]"
                       "object 69 .* joint -12[0-9]{2}\\.[0-9]" "object 70 .* joint -12[0-9]{2}\\.[0-9]"
                       "object 45 .* joint (8[5-9]|9[0-9])\\.[0-9]"
                       "object 218 .* pos 1[0-5][0-9]{2}\\.[0-9] -(9[89]|10[0-5])[0-9]{2}\\."
                       "object 220 .* pos 1[0-5][0-9]{2}\\.[0-9] -(9[89]|10[0-5])[0-9]{2}\\.")
  # Lara drives yacht 2566 from its anchorage (-36434, -16567) across the bay and is held at the sea's east edge
  # (docs/GAMEPLAY.md "Driving the yacht"); the wheel let go, she stands in the saloon of the yacht lying there.
  ou_receptacle_replay(yacht_drive l2_cliffclimb -36562,-16722,140,-135.2 2400 2566
                       "final tick 2400 .* state idle" "object 2566 ms_uo_yacht pos -1[1-4][0-9]{3}\\.[0-9] -1[5-9][0-9]{3}\\.")
  # Vulkan + RT sun shadows with the translated shaders on the spawns that lost the device (non-finite ray origins,
  # docs/RENDERING.md "Ray tracing"); 77 = skipped (no OU_GAME_DIR, display or ray-query device).
  add_test(NAME game_vulkan_rt_smoke COMMAND sh -c [=[
    [ -n "$OU_GAME_DIR" ] && [ -n "$DISPLAY$WAYLAND_DISPLAY" ] || exit 77
    game=$0
    for spot in 'l4_ballcourt -20066,14150,3540,0' 'l1_kraken_room -2204,-15106,2212,180'; do
      set -- $spot
      out=$("$game" --game-dir "$OU_GAME_DIR" --renderer vulkan --preset enhanced --shaders original --rt shadows \
              --level "pc-w\\$1.drm" --spawn "$2" --no-audio --no-movies --no-overlay --width 640 --height 360 --frames 40 2>&1)
      code=$?
      echo "$out" | grep -E '\[vk error\]|runtime[[:blank:]]+error:|ERROR: (Address|Leak)Sanitizer' && exit 1
      echo "$out" | grep -q 'ray queries yes' || exit 77
      echo "$out" | grep -E '^ou-game: (final tick|AO [^|]*\| RT )'
      [ $code -eq 0 ] && echo "$out" | grep -qE '^ou-game: AO [^|]*\| RT shadows .*BLAS' && ! echo "$out" | grep -q 'NOT ACTIVE' ||
        { echo "$out" | tail -n 20; echo "$1: exit $code"; exit 1; }
    done]=] $<TARGET_FILE:ou-game>)
  set_tests_properties(game_vulkan_rt_smoke PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 900 ENVIRONMENT "${OU_VK_TEST_ENV}")
  # Cutscene water (docs/formats/CINEMATICS.md "Water and clocks"): 080_tha_yacht's first 2 s on the sea, every stream frame
  # recorded by --cine-dump. Fails when a frame draws no water volume or its sea / frame clock does not move on (the cutscene's
  # water stood still up to 0.71: its frames were a frozen copy of the settings). 77 = skipped (no OU_GAME_DIR or display).
  add_test(NAME game_cine_water_clock COMMAND sh -c [=[
    [ -n "$OU_GAME_DIR" ] && [ -n "$DISPLAY$WAYLAND_DISPLAY" ] || exit 77
    out=$(mktemp -d)
    "$0" --game-dir "$OU_GAME_DIR" --renderer opengl --preset original --cine 080_tha_yacht --render-hz 30 --frames 60 \
      --cine-dump "$out/dump.json" --no-audio --no-overlay --width 160 --height 120 > "$out/log" 2>&1 || { tail -n 20 "$out/log"; rm -rf "$out"; exit 1; }
    awk '/"render_clock":/ { gsub(",", ""); r[n] = $2 } /"water_clock":/ { gsub(",", ""); w[n] = $2 }
         /"water_volumes":/ { gsub(",", ""); v[n++] = $2 }
         END { if (n < 55) { print "only " n " frame records"; exit 1 }
               for (i = 0; i < n; ++i) {
                 if (v[i] < 1) { print "frame record " i ": no water volume"; exit 1 }
                 if (i && (w[i] <= w[i - 1] || r[i] <= r[i - 1])) { print "frame record " i ": clock stood still (sea " w[i] ", frame " r[i] ")"; exit 1 } }
               if (w[n - 1] - w[0] < 1.8) { print "sea clock moved " w[n - 1] - w[0] " s over " n " frames"; exit 1 }
               print n " frames, sea clock " w[0] " -> " w[n - 1] " s, " v[0] " water volumes" }' "$out/dump.json"
    code=$?; rm -rf "$out"; exit $code]=] $<TARGET_FILE:ou-game>)
  set_tests_properties(game_cine_water_clock PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300 ENVIRONMENT "${OU_TEST_XDG_ENV}")
  # Stream effect records on stream actors (docs/formats/CINEMATICS.md "Missing environment"): 290_hel_gate's hammer 7148 (glow, the arcs to
  # Lara's hand) starts its effects on its posed bones, as tru.exe's instance segments (Wine: the blue glow in her hand at frame 263). Up to 0.72
  # they started at the intro, at the world origin. 330_hel_thralls' effect proxy co_hell_thrall 8259 (no meshes, 7 bones) whose smoke only starts
  # from the stream's records at frame 628 is kept and posed too; up to 0.72 it was dropped and its smoke burned at the intro, a dark-red blob in
  # front of the camera at frame 796. Read from OU_CINE_SCENE_LOG. 77 = skipped (no OU_GAME_DIR or display).
  add_test(NAME game_cine_effects_on_posed_actors COMMAND sh -c [=[
    [ -n "$OU_GAME_DIR" ] && [ -n "$DISPLAY$WAYLAND_DISPLAY" ] || exit 77
    for c in 290_hel_gate,200,7148 330_hel_thralls,640,8259; do
      name=${c%%,*}; rest=${c#*,}; frames=${rest%%,*}; uid=${rest#*,}
      log=$(OU_CINE_SCENE_LOG=1 "$0" --game-dir "$OU_GAME_DIR" --renderer opengl --preset original --cine $name --render-hz 30 --frames $frames \
        --no-audio --no-overlay --width 160 --height 120 2>&1) || { echo "$log" | tail -n 20; exit 1; }
      echo "$log" | grep -E "cinematic $name scene: frame [0-9]+ effect events on $uid run on its posed bones" || exit 1
    done]=] $<TARGET_FILE:ou-game>)
  set_tests_properties(game_cine_effects_on_posed_actors PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300 ENVIRONMENT "${OU_TEST_XDG_ENV}")
  # The level's animated objects keep animating under a cutscene (docs/formats/CINEMATICS.md "Missing environment", CineView::poseWorld): 080_tha_yacht's
  # macaws on the l2_cliffclimb ledges (2567, 2568) take their idle pose from the world's clip; up to 0.72 the cutscene drew them as they were at its start
  # (bind pose, wings spread). l1_ship_natla_room door 1291 stands open (its constructor's modifiable 7 (1): graph state idle_open); up to 0.72 it stood shut
  # in front of 060_med_natla's camera. Read from OU_CINE_SCENE_LOG. 77 = skipped (no OU_GAME_DIR or display).
  add_test(NAME game_cine_world_pose COMMAND sh -c [=[
    [ -n "$OU_GAME_DIR" ] && [ -n "$DISPLAY$WAYLAND_DISPLAY" ] || exit 77
    for c in 080_tha_yacht 060_med_natla; do
      log=$(OU_CINE_SCENE_LOG=1 "$0" --game-dir "$OU_GAME_DIR" --renderer opengl --preset original --cine $c --render-hz 30 --frames 5 \
        --no-audio --no-overlay --width 160 --height 120 2>&1) || { echo "$log" | tail -n 20; exit 1; }
      case $c in
        080*) echo "$log" | grep -E 'level object 2567 sa_uo_ambient_bird_a posed from the world' &&
                echo "$log" | grep -E 'level object 2568 sa_uo_ambient_bird_b posed from the world' || exit 1 ;;
        060*) echo "$log" | grep -E 'level object 1291 sh_ei_shiphall_door posed from the world' || exit 1 ;;
      esac
    done]=] $<TARGET_FILE:ou-game>)
  set_tests_properties(game_cine_world_pose PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300 ENVIRONMENT "${OU_TEST_XDG_ENV}")
  # 080_tha_yacht's macaws fly off the ledge mid-shot (docs/formats/CINEMATICS.md "Missing environment"): the cinematic_object's event 22 (l2_cliffclimb
  # 2562, script 9512 vt 45) sends both birds their fly-away command; tru.exe delivers it at stream frame 245 (Wine hook on 0x4A4D70), the stream's
  # effect event record (command 0x33). Up to 0.72 nothing sent it and the birds sat on the ledge all cutscene. Read from OU_CINE_SCENE_LOG. 77 = skipped (no OU_GAME_DIR or display).
  add_test(NAME game_cine_stream_events COMMAND sh -c [=[
    [ -n "$OU_GAME_DIR" ] && [ -n "$DISPLAY$WAYLAND_DISPLAY" ] || exit 77
    log=$(OU_CINE_SCENE_LOG=1 "$0" --game-dir "$OU_GAME_DIR" --renderer opengl --preset original --cine 080_tha_yacht --render-hz 30 --frames 250 \
      --no-audio --no-overlay --width 160 --height 120 2>&1) || { echo "$log" | tail -n 20; exit 1; }
    echo "$log" | grep -E 'cinematic 080_tha_yacht scene: frame 245 stream event 22 sent']=] $<TARGET_FILE:ou-game>)
  set_tests_properties(game_cine_stream_events PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300 ENVIRONMENT "${OU_TEST_XDG_ENV}")
  # Area marker in the player's unit (docs/formats/CINEMATICS.md "Missing environment"): 230_val_intro has two markers, l5_valgrind_tunnel's 7379 first,
  # then l5_startsnow's 7531. tru.exe anchors to the one in the player's unit (0x457100, cmp at 0x457671; Wine: the open snow plain); up to 0.72 the first
  # marker found anchored it in the tunnel's ice cliffs. Read from OU_CINE_SCENE_LOG. 77 = skipped (no OU_GAME_DIR or display).
  add_test(NAME game_cine_marker_unit COMMAND sh -c [=[
    [ -n "$OU_GAME_DIR" ] && [ -n "$DISPLAY$WAYLAND_DISPLAY" ] || exit 77
    log=$(OU_CINE_SCENE_LOG=1 "$0" --game-dir "$OU_GAME_DIR" --renderer opengl --preset original --cine 230_val_intro --render-hz 30 --frames 2 \
      --no-audio --no-overlay --width 160 --height 120 2>&1) || { echo "$log" | tail -n 20; exit 1; }
    echo "$log" | grep -E 'cinematic 230_val_intro scene: anchored to marker intro 7531 \(stream unit 21\) in the player.s unit l5_startsnow']=] $<TARGET_FILE:ou-game>)
  set_tests_properties(game_cine_marker_unit PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300 ENVIRONMENT "${OU_TEST_XDG_ENV}")
  # Jan Mayen starts 230_val_intro on the first tick after Load Game, before the next play draw. Compare
  # the snowfield and rider with the same slot loaded before renderer startup, not the title scene.
  add_test(NAME game_cine_menu_load_scene COMMAND sh -ec [=[
    [ -n "$OU_GAME_DIR" ] && [ -n "$DISPLAY$WAYLAND_DISPLAY" ] || exit 77
    out=$(mktemp -d)
    trap 'rm -rf "$out"' EXIT
    export XDG_DATA_HOME="$out/data" XDG_CONFIG_HOME="$out/config" XDG_STATE_HOME="$out/state"
    mkdir -p "$XDG_DATA_HOME/openunderworld/saves"
    # Legacy chapter shortcut from StreamReal.LegacyChapterStartHandsOffToTheTunnelOnce.
    printf 'OUSAVE 2 d4235d52 158\n%s' '{"chapter":5,"unit":"l5_startsnow","ticks":6,"script":{},"checkpoint":null,"player":{"state":"idle","pos":[712.66687,12055.27246,-640.73303],"yaw":-1.613584}}' \
      > "$XDG_DATA_HOME/openunderworld/saves/chapter-5.ousave"
    # A, W, Return: Load Game. Return twice: first slot. A, Return: confirm Yes.
    for key in 4 26 40 40 40 4 40; do printf '0 key %s 1\n0 key %s 0\n' "$key" "$key"; done > "$out/menu.events"
    run() {
      shot=$1; shift
      "$0" --game-dir "$OU_GAME_DIR" --renderer opengl --preset original --no-audio --no-movies --no-overlay --no-vsync \
        --sync-loads --width 320 --height 180 --render-hz 5 --frames 2 --cine-frames 648,924 --screenshot "$out/$shot.ppm" "$@"
    }
    run direct --load chapter-5 --replay-input /dev/null
    run menu --replay-input "$out/menu.events"
    for f in 648 924; do "$1" "$out/direct-$f.ppm" "$out/menu-$f.ppm"; done]=] $<TARGET_FILE:ou-game> $<TARGET_FILE:ou-imgdiff>)
  set_tests_properties(game_cine_menu_load_scene PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
  # Cutscene camera unit (docs/formats/CINEMATICS.md "Missing environment"): 275_hel_explosion frame 680 looks up from under the
  # ice, over l7_arctic_sea. The portal clips start at the camera's unit as tru.exe's scene does (0x5D4480 -> handler +0xE0); started
  # from the stream's unit (l7_thin_ice, up to 0.71) they clipped the sea away and 97% of the frame was one colour. Fails when one
  # colour covers half the frame or more. 77 = skipped (no OU_GAME_DIR or display).
  add_test(NAME game_cine_camera_unit COMMAND sh -c [=[
    [ -n "$OU_GAME_DIR" ] && [ -n "$DISPLAY$WAYLAND_DISPLAY" ] || exit 77
    out=$(mktemp -d)
    "$0" --game-dir "$OU_GAME_DIR" --renderer opengl --preset original --cine 275_hel_explosion --render-hz 30 --frames 690 \
      --cine-frames 680 --screenshot "$out/f.ppm" --no-audio --no-overlay --width 160 --height 120 > "$out/log" 2>&1 &&
      [ -f "$out/f-680.ppm" ] || { tail -n 20 "$out/log"; rm -rf "$out"; exit 1; }
    n=$(tail -c 57600 "$out/f-680.ppm" | od -An -tx1 -v -w3 | sort | uniq -c | sort -rn | awk 'NR == 1 { print $1 }')
    echo "275_hel_explosion frame 680: the most common colour covers $n of 19200 pixels"; rm -rf "$out"; [ "$n" -lt 9600 ]]=] $<TARGET_FILE:ou-game>)
  set_tests_properties(game_cine_camera_unit PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300 ENVIRONMENT "${OU_TEST_XDG_ENV}")
  # Cutscene frame settings: the play upscaler reaches cutscene frames (--upscaler fsr; up to 0.71 they dropped it and drew at native
  # resolution), the camera's near plane is tru.exe's 16 (CineWineRef23 Wine projections; ours used 2), and the frame has a Finish bloom:
  # under the stream it is Lara's cutscene grade (filter 23, started by the stream's start record, bloom 0.065 like l2_cliffclimb's own), the
  # unit's filter being off (command 0x34, docs/formats/CINEMATICS.md "Stream effect events"); up to 0.71 neither reached cutscenes. Vulkan: FSR exists only there (other backends ignore the setting).
  add_test(NAME game_cine_frame_settings COMMAND sh -c [=[
    [ -n "$OU_GAME_DIR" ] && [ -n "$DISPLAY$WAYLAND_DISPLAY" ] || exit 77
    out=$(mktemp -d)
    "$0" --game-dir "$OU_GAME_DIR" --renderer vulkan --preset original --upscaler fsr --cine 080_tha_yacht --render-hz 30 --frames 5 \
      --cine-dump "$out/dump.json" --no-audio --no-overlay --width 160 --height 120 > "$out/log" 2>&1 || { tail -n 20 "$out/log"; rm -rf "$out"; exit 1; }
    fsr=$(grep -c '"upscaler": "fsr"' "$out/dump.json"); near=$(grep -c '"camera_near": 16.0' "$out/dump.json")
    bloom=$(grep -cE '"screen_filter_bloom": 0\.0*[1-9]' "$out/dump.json"); rm -rf "$out"
    echo "$fsr frame records with the fsr upscaler, $near with near plane 16, $bloom with a screen filter bloom"
    [ "$fsr" -ge 4 ] && [ "$near" -ge 4 ] && [ "$bloom" -ge 4 ]]=] $<TARGET_FILE:ou-game>)
  set_tests_properties(game_cine_frame_settings PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300 ENVIRONMENT "${OU_TEST_XDG_ENV}")
  # The unit look follows Lara's streamed position (docs/formats/CINEMATICS.md "Missing environment"): tru.exe blends it every drawn frame
  # (0x5D9F90 -> 0x5C7CA0) at the player instance, which the stream moves with Lara's root bone (0x455104). 300_hel_mother's Lara leaves a
  # portal's blend zone at frame 161 (Original far plane 42391 -> 37927). Up to 0.71 the look was taken once at the start (never logged).
  add_test(NAME game_cine_player_look COMMAND sh -c [=[
    [ -n "$OU_GAME_DIR" ] && [ -n "$DISPLAY$WAYLAND_DISPLAY" ] || exit 77
    log=$(OU_CINE_SCENE_LOG=1 "$0" --game-dir "$OU_GAME_DIR" --renderer opengl --preset original --cine 300_hel_mother --render-hz 30 --frames 200 \
      --no-audio --no-overlay --width 160 --height 120 2>&1) || { echo "$log" | tail -n 20; exit 1; }
    looks=$(echo "$log" | grep -E 'scene: frame [0-9]+ look at Lara' | grep -oE 'far [0-9]+' | sort -u | wc -l)
    echo "$looks different far planes from the look at Lara"; [ "$looks" -ge 2 ]]=] $<TARGET_FILE:ou-game>)
  set_tests_properties(game_cine_player_look PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300 ENVIRONMENT "${OU_TEST_XDG_ENV}")
  # Cutscene weather (docs/formats/CINEMATICS.md "Missing environment"): tru.exe runs its weather under streams (0x5DFBE0 ->
  # 0x547220 -> 0x546FC0 Weather_Process); 260_ship_intro's script sets rain 50% and the original shows rain in every outdoor shot.
  # Up to 0.71 cutscenes neither ticked nor drew it. Fails when no rain drop falls in the first 4 s. 77 = skipped (no OU_GAME_DIR or display).
  add_test(NAME game_cine_weather COMMAND sh -c [=[
    [ -n "$OU_GAME_DIR" ] && [ -n "$DISPLAY$WAYLAND_DISPLAY" ] || exit 77
    log=$("$0" --game-dir "$OU_GAME_DIR" --renderer opengl --preset original --cine 260_ship_intro --render-hz 30 --frames 120 \
      --no-audio --no-overlay --width 160 --height 120 2>&1) || { echo "$log" | tail -n 20; exit 1; }
    echo "$log" | grep -E '^ou-game: cinematic weather: [1-9][0-9]* rain drops']=] $<TARGET_FILE:ou-game>)
  set_tests_properties(game_cine_weather PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300 ENVIRONMENT "${OU_TEST_XDG_ENV}")
  # The Enhanced weather (graphics.weather, fx::Precip) in cutscenes as play draws it: 260_ship_intro with the Enhanced preset (weather auto,
  # script rain 50%). Up to 0.71 only play built it; cutscenes drew no Enhanced rain. Fails without the cutscene's first particles in 4 s.
  add_test(NAME game_cine_enhanced_weather COMMAND sh -c [=[
    [ -n "$OU_GAME_DIR" ] && [ -n "$DISPLAY$WAYLAND_DISPLAY" ] || exit 77
    log=$("$0" --game-dir "$OU_GAME_DIR" --renderer opengl --preset enhanced --rt off --upscaler off --frame-generation off --cine 260_ship_intro \
      --render-hz 30 --frames 120 --no-audio --no-overlay --width 160 --height 120 2>&1) || { echo "$log" | tail -n 20; exit 1; }
    echo "$log" | grep -E '^ou-game: cinematic weather: [1-9][0-9]* Enhanced rain particles']=] $<TARGET_FILE:ou-game>)
  set_tests_properties(game_cine_enhanced_weather PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300 ENVIRONMENT "${OU_TEST_XDG_ENV}")
  # Level objects a script hides under a stream leave the cutscene (docs/formats/CINEMATICS.md "Missing environment"): 245_val_yeti's
  # cinematic_object hides ar_uo_lying_yeti 7036 at the first world tick, the stream's own yeti takes its place; up to 0.71 the cutscene kept
  # drawing the level's copy (two yetis lying in each other). Read from OU_CINE_SCENE_LOG. 77 = skipped (no OU_GAME_DIR or display).
  add_test(NAME game_cine_hidden_objects COMMAND sh -c [=[
    [ -n "$OU_GAME_DIR" ] && [ -n "$DISPLAY$WAYLAND_DISPLAY" ] || exit 77
    log=$(OU_CINE_SCENE_LOG=1 "$0" --game-dir "$OU_GAME_DIR" --renderer opengl --preset original --cine 245_val_yeti --render-hz 30 --frames 90 \
      --no-audio --no-overlay --width 160 --height 120 2>&1) || { echo "$log" | tail -n 20; exit 1; }
    echo "$log" | grep -E 'scene: level object 7036 collapsed \(hidden by a script\)' &&
      ! echo "$log" | grep -E 'level object 7036 .*the cutscene still draws it']=] $<TARGET_FILE:ou-game>)
  set_tests_properties(game_cine_hidden_objects PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300 ENVIRONMENT "${OU_TEST_XDG_ENV}")
  # Cutscene spot shadow maps (docs/formats/CINEMATICS.md "Cutscene lighting"): 030_med_yacht frame 1107 is a close-up of the photo, which the rig's
  # shadow spot #2 (ch7 set) cannot reach (tru.exe 0x50C420 PCRenderLight_RenderSpotShadowMap; Wine mean luminance 25). Up to 0.71 the Original
  # preset drew no light shadow maps and the light lit it (mean 91). Fails when the frame's mean luminance is 50 or more, in either renderer.
  add_test(NAME game_cine_spot_shadows COMMAND sh -c [=[
    [ -n "$OU_GAME_DIR" ] && [ -n "$DISPLAY$WAYLAND_DISPLAY" ] || exit 77
    for r in opengl vulkan; do
      out=$(mktemp -d)
      "$0" --game-dir "$OU_GAME_DIR" --renderer $r --preset original --rt off --upscaler off --frame-generation off --cine 030_med_yacht \
        --render-hz 30 --frames 1110 --cine-frames 1107 --screenshot "$out/f.ppm" --no-audio --no-overlay --width 160 --height 120 > "$out/log" 2>&1 &&
        [ -f "$out/f-1107.ppm" ] || { tail -n 20 "$out/log"; rm -rf "$out"; exit 1; }
      y=$(tail -c 57600 "$out/f-1107.ppm" | od -An -tu1 -v -w3 | awk '{ s += 0.2126 * $1 + 0.7152 * $2 + 0.0722 * $3 } END { printf "%d", s / NR }')
      rm -rf "$out"; echo "$r: mean luminance $y (tru.exe 25)"; [ "$y" -lt 50 ] || exit 1
    done]=] $<TARGET_FILE:ou-game>)
  set_tests_properties(game_cine_spot_shadows PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600 ENVIRONMENT "${OU_TEST_XDG_ENV}")
  # Lara's draw groups as the cutscene's start handler leaves them (docs/formats/CINEMATICS.md "Lara's outfit and carried items"): l1_seatop's
  # cinematic 997 hides group 3 (dive harness and tank) through instance 61 before 030_med_yacht plays [O Wine: player +0x23C = 0xE07]; up to
  # 0.71 the cutscene drew Lara from the scene built before that call and showed the harness. Fails without bit 2 in the start's mask or without
  # a dropped primgroup. 77 = skipped (no OU_GAME_DIR or display).
  add_test(NAME game_cine_lara_draw_groups COMMAND sh -c [=[
    [ -n "$OU_GAME_DIR" ] && [ -n "$DISPLAY$WAYLAND_DISPLAY" ] || exit 77
    log=$(OU_CINE_SCENE_LOG=1 "$0" --game-dir "$OU_GAME_DIR" --renderer opengl --preset original --cine 030_med_yacht --render-hz 30 --frames 5 \
      --no-audio --no-overlay --width 160 --height 120 2>&1) || { echo "$log" | tail -n 20; exit 1; }
    echo "$log" | grep -E 'scene: Lara draw groups hidden 0x[0-9a-f]*[4-7c-f] \([1-9][0-9]* primgroups dropped']=] $<TARGET_FILE:ou-game>)
  set_tests_properties(game_cine_lara_draw_groups PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300 ENVIRONMENT "${OU_TEST_XDG_ENV}")
  # Lara's weapons in cutscenes (docs/formats/CINEMATICS.md "Lara's outfit and carried items"): the cinematic base's start (3523 fn 10) hides
  # weapon slots 0 (handguns), 2 (Mjolnir) and 7 through larabase 16 with `invslot` locals, 030's start also slot 1 (the speargun); the rest
  # ride her stream pose at their play mounts. Wine: 030 no weapon, 260 the assault rifle on her back (marker 15). Up to 0.71 the slot locals
  # read 0 and the cutscene drew no weapon at all.
  add_test(NAME game_cine_lara_weapons COMMAND sh -c [=[
    [ -n "$OU_GAME_DIR" ] && [ -n "$DISPLAY$WAYLAND_DISPLAY" ] || exit 77
    for case in "030_med_yacht:carries no weapon (weapon slots hidden 0x87)" "260_ship_intro:carries rifle@15 (weapon slots hidden 0x85)"; do
      log=$(OU_CINE_SCENE_LOG=1 "$0" --game-dir "$OU_GAME_DIR" --renderer opengl --preset original --cine "${case%%:*}" --render-hz 30 --frames 5 \
        --no-audio --no-overlay --width 160 --height 120 2>&1) || { echo "$log" | tail -n 20; exit 1; }
      echo "$log" | grep -F "scene: Lara ${case#*:}" || { echo "${case%%:*}: no 'Lara ${case#*:}'"; echo "$log" | grep 'Lara carries'; exit 1; }
    done]=] $<TARGET_FILE:ou-game>)
  set_tests_properties(game_cine_lara_weapons PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300 ENVIRONMENT "${OU_TEST_XDG_ENV}")
  # Lara's grapple (g_grapple, carried slot 3; no cinematic hides it) hangs at her HInfo marker 9 on her right hip (g_grapple data +0xB4 {in hand
  # 30, stowed 9}). Wine 080_tha_yacht frame 800: the silver grapple at her right hip, box mean 107.8, 29 % of it brighter than 150 at
  # 320 x 180. Up to 0.72 ours drew no grapple model at all (box mean 42.0, 0.4 % bright); now 104.0 / 27 %. 77 = skipped (no OU_GAME_DIR,
  # display or numpy / Pillow).
  add_test(NAME game_cine_lara_grapple COMMAND sh -c [=[
    [ -n "$OU_GAME_DIR" ] && [ -n "$DISPLAY$WAYLAND_DISPLAY" ] && python3 -c 'import numpy, PIL' 2>/dev/null || exit 77
    out=$(mktemp -d)
    "$0" --game-dir "$OU_GAME_DIR" --renderer vulkan --preset original --rt off --upscaler off --frame-generation off --render-hz 30 \
      --no-audio --no-overlay --no-vsync --width 320 --height 180 --cine 080_tha_yacht --frames 805 --cine-frames 800 \
      --screenshot "$out/f.ppm" > "$out/cine.log" 2>&1 && [ -f "$out/f-800.ppm" ] || { tail -n 10 "$out/cine.log"; rm -rf "$out"; exit 1; }
    python3 -c 'import sys, numpy as n; from PIL import Image
a = n.asarray(Image.open(sys.argv[1]).convert("L"), float)[155:178, 133:163]; m, b = a.mean(), (a > 150).mean()
print("080 frame 800 right hip: mean %.1f, bright %.3f (Wine 107.8 / 0.288, no grapple 42.0 / 0.004)" % (m, b)); sys.exit(not (m >= 70 and b >= 0.12))' "$out/f-800.ppm"
    r=$?; rm -rf "$out"; exit $r]=] $<TARGET_FILE:ou-game>)
  set_tests_properties(game_cine_lara_grapple PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300 ENVIRONMENT "${OU_TEST_XDG_ENV}")
  # A stream without a Lara track (330_hel_thralls) leaves Lara to the game loop: tru.exe draws her in her play pose where play left her
  # [O Wine 330 frames 159 / 796 / 1115, Lara spawned by `goto` at -26744.7 2546.4 11479.5 = ours -28256.6 -74.5 7373.8: start checkpoint
  # 8176]. --cine of such a stream starts her where tru.exe's fresh load does, on the unit's start checkpoint (0x5D40C0). Frame 159 then
  # shows her right of the thrall; spawned on the 'player' intro 8175 (784 units off, what --cine used before) it does not. Up to 0.71 her
  # meshes were never posed without a track, so both runs drew the same (no Lara).
  add_test(NAME game_cine_lara_without_track COMMAND sh -c [=[
    [ -n "$OU_GAME_DIR" ] && [ -n "$DISPLAY$WAYLAND_DISPLAY" ] && python3 -c 'import numpy, PIL' 2>/dev/null || exit 77
    out=$(mktemp -d); game=$0
    set -- --game-dir "$OU_GAME_DIR" --renderer vulkan --preset original --render-hz 30 --no-audio --no-overlay --no-vsync --width 320 --height 180 \
      --cine 330_hel_thralls --frames 162 --cine-frames 159
    "$game" "$@" --screenshot "$out/at.ppm" > "$out/at.log" 2>&1 && grep -q "spawn start checkpoint 8176" "$out/at.log" &&
      "$game" "$@" --spawn -29036.3,0,7357.2,0 --screenshot "$out/away.ppm" > "$out/away.log" 2>&1 && [ -f "$out/at-159.ppm" ] && [ -f "$out/away-159.ppm" ] ||
      { tail -n 10 "$out/at.log" "$out/away.log"; rm -rf "$out"; exit 1; }
    python3 - "$out/at-159.ppm" "$out/away-159.ppm" <<'PY'; r=$?; rm -rf "$out"; exit $r
import sys
import numpy as np
from PIL import Image
at, away = (np.asarray(Image.open(p).convert('RGB'), float)[81:171, 253:285] for p in sys.argv[1:3]) # where Wine shows her
d = np.abs(at - away).mean()
print(f"330 frame 159, Lara's box: mean abs difference with / without her there {d:.2f}")
sys.exit(0 if d >= 8 else 1)
PY
  ]=] $<TARGET_FILE:ou-game>)
  set_tests_properties(game_cine_lara_without_track PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300 ENVIRONMENT "${OU_TEST_XDG_ENV}")
  # Play / cutscene drift guard: 080_tha_yacht frame 100 (cliffs, no actor in view) against a play frame of l2_cliffclimb at the exact stream
  # camera (Lara spawned out of view), both at the same frame clock (play frame 100 at 30 Hz = the cutscene's 3.33 s: foliage sways alike).
  # Any per-frame render input that one path sets and the other forgets shows here. The cutscene runs its stream's effect events (CINEMATICS.md
  # "Stream effect events"): they switch the unit's own filter off and start Lara's filter 23, byte-identical to it, and the camcorder
  # viewfinder (fx_cinematics 22 / 19, frames 0-301), which tru.exe draws over this frame too. No other frame serves: after 301 every shot
  # holds a stream-only actor (Lara, the yacht's cabin and roof, the laptop) or pans (760: SSIM 0.92 at the dump camera, a sub-frame offset).
  # So the two frames are compared box-downscaled to 40x22 (the scan lines averaged out) inside the icons. The band for the lift of every
  # channel, [2.5, 4.5], comes from Wine: tru.exe's frame 100 (CineOverlay23, 1280x720 inside the icons) is 59.3 / 62.4 / 50.6 against
  # 55.9 / 59.4 / 47.4 for the play-like grade, about +3.4, and ours lifts 3.34 / 3.38 / 3.37 at correlation 0.967. It catches (1) a
  # missing grade: Lara's filter 23 gone (it died after 1 s while her owner was play's transient -1) or the unit filter missing (up to
  # 0.71) puts the lift at or below 0; (2) a missing or extra unit filter or viewfinder, a wrong camera, clock or scene: the lift leaves the
  # band or the correlation drops below 0.95. 77 = skipped (no OU_GAME_DIR, display or numpy / Pillow).
  add_test(NAME game_cine_play_parity COMMAND sh -c [=[
    [ -n "$OU_GAME_DIR" ] && [ -n "$DISPLAY$WAYLAND_DISPLAY" ] && python3 -c 'import numpy, PIL' 2>/dev/null || exit 77
    out=$(mktemp -d); game=$0
    set -- --game-dir "$OU_GAME_DIR" --renderer vulkan --preset original --render-hz 30 --no-audio --no-overlay --no-vsync --width 320 --height 180
    "$game" "$@" --cine 080_tha_yacht --frames 105 --cine-frames 100 --screenshot "$out/cine.ppm" > "$out/cine.log" 2>&1 &&
      "$game" "$@" --level 'pc-w\l2_cliffclimb.drm' --spawn -45017.1,-26283.5,-0.1,0 --no-movies --frames 100 --screenshot "$out/play.ppm" \
        --camera -34611.398438,-14944.406250,561.168762,-33997.589844,-14211.353516,854.206665,-0.1880701,-0.2243918,0.9561789,16.2622414,16 \
        > "$out/play.log" 2>&1 && [ -f "$out/cine-100.ppm" ] && [ -f "$out/play.ppm" ] ||
      { tail -n 10 "$out/cine.log" "$out/play.log"; rm -rf "$out"; exit 1; }
    python3 - "$out/cine-100.ppm" "$out/play.ppm" <<'PY'; r=$?; rm -rf "$out"; exit $r
import sys
import numpy as np
from PIL import Image
a, b = (np.asarray(Image.open(p).convert('RGB').resize((40, 22), Image.BOX), float)[3:19, 2:38] for p in sys.argv[1:3])
lift = (a - b).reshape(-1, 3).mean(0); corr = np.corrcoef(a.ravel(), b.ravel())[0, 1]
print(f"080 frame 100 vs play (40x22): lift {lift.round(2)}, correlation {corr:.4f}")
sys.exit(0 if (lift >= 2.5).all() and (lift <= 4.5).all() and corr >= 0.95 else 1)
PY
  ]=] $<TARGET_FILE:ou-game>)
  set_tests_properties(game_cine_play_parity PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300 ENVIRONMENT "${OU_TEST_XDG_ENV}")
  # l1_ship_natla_room in play at tru.exe's own camera (Wine scene-projection record: 45 deg vertical FOV, near 16; tru.exe's goto
  # frame = ours + (-81.2, 2462.2, -13834.4)). Its unit filter has a Finish without curves (amount 1.5), which tru.exe draws with
  # its no-curves pixel shader (c * c.a * a, .shad record at file 0x4C329C): Wine walls / ceiling luma 29.2 / 37.4 at 1280 x 720
  # (bloom zeroed in tru.exe: 19.3 / 25.2). Ours at 320 x 180: 30.2 / 39.4; with the curves shader's extra `+ c` (up to 0.71):
  # 44.5 / 57.3. 77 = skipped (no OU_GAME_DIR, display or numpy / Pillow).
  add_test(NAME game_natla_bloom COMMAND sh -c [=[
    [ -n "$OU_GAME_DIR" ] && [ -n "$DISPLAY$WAYLAND_DISPLAY" ] && python3 -c 'import numpy, PIL' 2>/dev/null || exit 77
    out=$(mktemp -d)
    "$0" --game-dir "$OU_GAME_DIR" --renderer vulkan --preset original --render-hz 30 --no-audio --no-overlay --no-vsync --width 320 \
      --height 180 --level 'pc-w\l1_ship_natla_room.drm' --spawn -559.9,-2824.3,182.0,36.62 --no-movies --frames 30 \
      --camera -1562.0,-3583.9,649.9,-763.6,-2981.8,645.6,0.0035,0.0026,1.0,45,16 --screenshot "$out/play.ppm" > "$out/play.log" 2>&1 &&
      [ -f "$out/play.ppm" ] || { tail -n 10 "$out/play.log"; rm -rf "$out"; exit 1; }
    python3 -c 'import sys, numpy as n; from PIL import Image
a = n.asarray(Image.open(sys.argv[1]).convert("L"), float); wall, ceil = a[62:82, 175:300].mean(), a[5:30, 125:225].mean()
print("natla room walls %.1f ceiling %.1f (Wine 29.2 / 37.4)" % (wall, ceil)); sys.exit(not (25 <= wall <= 35 and 32 <= ceil <= 44))' "$out/play.ppm"
    r=$?; rm -rf "$out"; exit $r]=] $<TARGET_FILE:ou-game>)
  set_tests_properties(game_natla_bloom PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300 ENVIRONMENT "${OU_TEST_XDG_ENV}")
  # l7_yggdrasil in play: the thralls far down the next hall (viking / yeti, ~14000 units away) are outside the view cone, so
  # EnemyMeshes never posed them and their composed bind-pose meshes stood T-posed at the world origin, around Lara at the spawn
  # (up to 0.72). Wine (goto l7_yggdrasil, tru.exe camera 1264 behind Lara): the hall and its waterfall behind her, no figure.
  # The upper middle of the frame (hall back wall) is blue there: mean blue ~155 of 255 at 1280 x 720; ~59 with the figures.
  # 77 = skipped (no OU_GAME_DIR, display or numpy / Pillow).
  add_test(NAME game_far_enemies_posed COMMAND sh -c [=[
    [ -n "$OU_GAME_DIR" ] && [ -n "$DISPLAY$WAYLAND_DISPLAY" ] && python3 -c 'import numpy, PIL' 2>/dev/null || exit 77
    out=$(mktemp -d)
    "$0" --game-dir "$OU_GAME_DIR" --renderer vulkan --preset original --rt off --upscaler off --frame-generation off --render-hz 30 \
      --no-audio --no-overlay --no-vsync --width 320 --height 180 --level 'pc-w\l7_yggdrasil.drm' --no-movies --frames 30 \
      --screenshot "$out/play.ppm" > "$out/play.log" 2>&1 && [ -f "$out/play.ppm" ] || { tail -n 10 "$out/play.log"; rm -rf "$out"; exit 1; }
    python3 -c 'import sys, numpy as n; from PIL import Image
b = n.asarray(Image.open(sys.argv[1]).convert("RGB"), float)[18:81, 112:208, 2].mean()
print("l7_yggdrasil spawn: hall back wall mean blue %.1f (no figure ~155, T-posed thralls ~59)" % b); sys.exit(not b >= 100)' "$out/play.ppm"
    r=$?; rm -rf "$out"; exit $r]=] $<TARGET_FILE:ou-game>)
  set_tests_properties(game_far_enemies_posed PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300 ENVIRONMENT "${OU_TEST_XDG_ENV}")
  # 245_val_yeti frame 112 is sharp in tru.exe (Wine: mean horizontal gradient 3.14 at 640 x 360). Its grade filter (Lara's stream
  # filter, the unit's own resource) has a feedback block amount 0 / keep 1, which ours read swapped (keep 0, amount 1: the frame
  # replaced by its half-size copy, a smear: gradient 0.23 up to 0.71). Ours now 3.35 (OpenGL 3.39). 77 = skipped (no OU_GAME_DIR, display or numpy / Pillow).
  add_test(NAME game_cine_feedback_sharp COMMAND sh -c [=[
    [ -n "$OU_GAME_DIR" ] && [ -n "$DISPLAY$WAYLAND_DISPLAY" ] && python3 -c 'import numpy, PIL' 2>/dev/null || exit 77
    out=$(mktemp -d)
    "$0" --game-dir "$OU_GAME_DIR" --renderer vulkan --preset original --rt off --upscaler off --frame-generation off --render-hz 30 \
      --no-audio --no-overlay --no-vsync --width 640 --height 360 --cine 245_val_yeti --frames 116 --cine-frames 112 \
      --screenshot "$out/f.ppm" > "$out/cine.log" 2>&1 && [ -f "$out/f-112.ppm" ] || { tail -n 10 "$out/cine.log"; rm -rf "$out"; exit 1; }
    python3 -c 'import sys, numpy as n; from PIL import Image
g = n.asarray(Image.open(sys.argv[1]).convert("L"), float); s = n.abs(n.diff(g, axis=1)).mean()
print("245 frame 112 gradient %.2f (Wine 3.14)" % s); sys.exit(not s >= 2.5)' "$out/f-112.ppm"
    r=$?; rm -rf "$out"; exit $r]=] $<TARGET_FILE:ou-game>)
  set_tests_properties(game_cine_feedback_sharp PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300 ENVIRONMENT "${OU_TEST_XDG_ENV}")
  # The cutscene's effect events (pc-w\cinstream\<name>.drm section 0, docs/formats/CINEMATICS.md "Stream effect events"): 080_tha_yacht's frame-0
  # records start fx_cinematics (l2_cliffclimb intro 3942) filter 19, the camcorder viewfinder's scan lines, and its frame-301 record removes it;
  # 030_med_yacht's frame-0 record starts fx_cine_ship_funnel's plume on 1808 and its frame-350 `0x18 0xFFFF` removes it (0x52F4D0 takes the
  # owner's emitters and particles too; Wine: plume at ~f250, gone by ~f420); its frame-10 script call sends its cinematic_object event 9.
  # Lara's start-record filter (080: 23, the cutscene grade) is endless: it must still run at frame 320 (it died after 1 s while her stream
  # owner was play's transient -1). Up to 0.72 no stream DRM was read.
  add_test(NAME game_cine_effect_events COMMAND sh -c [=[
    [ -n "$OU_GAME_DIR" ] && [ -n "$DISPLAY$WAYLAND_DISPLAY" ] || exit 77
    out=$(mktemp -d)
    OU_CINE_FX_STATS=10,320 "$0" --game-dir "$OU_GAME_DIR" --renderer opengl --preset original --cine 080_tha_yacht --render-hz 30 --frames 325 \
      --no-audio --no-overlay --width 160 --height 120 > "$out/080" 2>&1 || { tail -n 20 "$out/080"; rm -rf "$out"; exit 1; }
    OU_CINE_FX_STATS=300,360 "$0" --game-dir "$OU_GAME_DIR" --renderer opengl --preset original --cine 030_med_yacht --render-hz 30 --frames 365 --cine-dump "$out/dump.json" \
      --no-audio --no-overlay --width 160 --height 120 > "$out/030" 2>&1 || { tail -n 20 "$out/030"; rm -rf "$out"; exit 1; }
    stats() { awk -v f="fx stats frame $2 " 'index($0, f) { on = 1; next } /^ou-game:/ { on = 0 } on' "$out/$1" | grep -c "^$3 "; }
    on=$(stats 080 10 '3942 fx_cinematics filter 19'); off=$(stats 080 320 '3942 fx_cinematics filter 19')
    plume=$(stats 030 300 '1808 fx_cine_ship_funnel emitter 0'); plumeOff=$(stats 030 360 '1808 fx_cine_ship_funnel')
    grade=$(stats 080 320 '1 lara filter 23')
    ev=$(tr -d ' \n' < "$out/dump.json" | grep -o '"events":\[9\]' | wc -l); rm -rf "$out"
    echo "viewfinder filter at frame 10: $on, at 320: $off; Lara's grade at 320: $grade; 030 funnel plume at 300: $plume, at 360: $plumeOff; 030 frame records with event 9: $ev"
    [ "$on" = 1 ] && [ "$off" = 0 ] && [ "$grade" = 1 ] && [ "$plume" = 1 ] && [ "$plumeOff" = 0 ] && [ "$ev" = 1 ]]=] $<TARGET_FILE:ou-game>)
  set_tests_properties(game_cine_effect_events PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300 ENVIRONMENT "${OU_TEST_XDG_ENV}")
  # The camcorder viewfinder's scan lines (fx_cinematics filter 19, material 847, pixel program 14; docs/formats/EFFECTS.md "Material quads"):
  # tru.exe draws 1 - texture(v x 6) (the c101.w = 0 scroll term is 0 under D3D9's 0 x anything = 0, so `cmp` picks 1 - line) at the D3D9
  # texcoord v = 1 - row / height. Wine 080 frame 100: its rows' high-pass profile fits that model (r 0.94); ours up to 0.73 drew `line` at the
  # pixel-centre v (r -0.55 against the model). Texture 158 is 64 rows alternating 0 / 1, tiled 6 x 6. 77 = skipped.
  add_test(NAME game_cine_scan_lines COMMAND sh -c [=[
    [ -n "$OU_GAME_DIR" ] && [ -n "$DISPLAY$WAYLAND_DISPLAY" ] && python3 -c 'import numpy, PIL' 2>/dev/null || exit 77
    for r in opengl vulkan; do
      out=$(mktemp -d)
      "$0" --game-dir "$OU_GAME_DIR" --renderer $r --preset original --rt off --upscaler off --frame-generation off --cine 080_tha_yacht \
        --render-hz 30 --frames 103 --cine-frames 100 --screenshot "$out/f.ppm" --no-audio --no-overlay --width 1280 --height 720 > "$out/log" 2>&1 &&
        [ -f "$out/f-100.ppm" ] || { tail -n 20 "$out/log"; rm -rf "$out"; exit 1; }
      python3 - "$out/f-100.ppm" $r <<'PY' || { rm -rf "$out"; exit 1; }
import sys
import numpy as np
from PIL import Image
hp = lambda r: r - np.convolve(r, np.ones(15) / 15, 'same')
rows = np.arange(60, 700)
t = (1 - rows / 720) * 384 - 0.5; i = np.floor(t).astype(int); f = t - i
model = hp(1 - ((i % 2) * (1 - f) + ((i + 1) % 2) * f))
got = hp(np.asarray(Image.open(sys.argv[1]).convert('L'), float)[60:700, 100:1100].mean(1))
r = np.corrcoef(model[20:-20], got[20:-20])[0, 1]
print(f"{sys.argv[2]}: scan-line rows vs tru.exe's model r {r:.3f} (Wine 0.94)")
sys.exit(0 if r >= 0.8 else 1)
PY
      rm -rf "$out"
    done]=] $<TARGET_FILE:ou-game>)
  set_tests_properties(game_cine_scan_lines PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600 ENVIRONMENT "${OU_TEST_XDG_ENV}")
  # Sprites without a material draw sat(2 x texture x colour) for colour and alpha (tru.exe D3D9: stage 0 COLOROP / ALPHAOP MODULATE2X,
  # SRCALPHA source blend; docs/formats/EFFECTS.md "Rendering"). The l1_ship_sinking_hall fire's sparks (fx_ship_fire / fx_sparks, key alphas
  # above 0x80) fly into the top 60 rows of this view alone: 355 pixels brighter than 60 there (both renderers); up to 0.73 the colour's alpha
  # was capped at 1 before the texture multiply and only 159 were.
  add_test(NAME game_fx_sprite_modulate2x COMMAND sh -c [=[
    [ -n "$OU_GAME_DIR" ] && [ -n "$DISPLAY$WAYLAND_DISPLAY" ] && python3 -c 'import numpy, PIL' 2>/dev/null || exit 77
    for r in opengl vulkan; do
      out=$(mktemp -d)
      "$0" --game-dir "$OU_GAME_DIR" --renderer $r --preset original --rt off --upscaler off --frame-generation off \
        --level 'pc-w\l1_ship_sinking_hall.drm' --spawn -6616.6,1504.1,410,90 --camera -12500,-600,500,-14000,82,100,0,0,1,60 \
        --render-hz 30 --frames 360 --screenshot "$out/f.ppm" --no-audio --no-overlay --width 1280 --height 720 > "$out/log" 2>&1 &&
        [ -f "$out/f.ppm" ] || { tail -n 20 "$out/log"; rm -rf "$out"; exit 1; }
      python3 - "$out/f.ppm" $r <<'PY' || { rm -rf "$out"; exit 1; }
import sys
import numpy as np
from PIL import Image
top = np.asarray(Image.open(sys.argv[1]).convert('RGB'), dtype=np.int32)[0:60]
n = int((top.max(2) > 60).sum())
print(sys.argv[2], 'spark pixels', n)
sys.exit(0 if n >= 260 else 1)
PY
      rm -rf "$out"
    done]=] $<TARGET_FILE:ou-game>)
  set_tests_properties(game_fx_sprite_modulate2x PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600 ENVIRONMENT "${OU_TEST_XDG_ENV}")
  # Cutscene light switches and the sun's receiver mask (docs/formats/CINEMATICS.md "Cutscene lighting"): 110_tha_yachtexit frame 562 shows the
  # laptop on the yacht and, on its screen, the lab. tru.exe (Wine): laptop body mean 22, screen 58. Up to 0.73 ours lit the laptop with the
  # sun (body 64; the sun's record mask misses the actors, 0x5C6530) and kept the lab light off (screen 29; it is on in cutscenes, record +0x8B,
  # 0x5CC190). Fails with the body at 40 or more or the screen under 45, in either renderer.
  add_test(NAME game_cine_yacht_lighting COMMAND sh -c [=[
    [ -n "$OU_GAME_DIR" ] && [ -n "$DISPLAY$WAYLAND_DISPLAY" ] && python3 -c 'import numpy, PIL' 2>/dev/null || exit 77
    for r in opengl vulkan; do
      out=$(mktemp -d)
      "$0" --game-dir "$OU_GAME_DIR" --renderer $r --preset original --rt off --upscaler off --frame-generation off --cine 110_tha_yachtexit \
        --render-hz 30 --frames 565 --cine-frames 562 --screenshot "$out/f.ppm" --no-audio --no-overlay --width 640 --height 360 > "$out/log" 2>&1 &&
        [ -f "$out/f-562.ppm" ] || { tail -n 20 "$out/log"; rm -rf "$out"; exit 1; }
      python3 - "$out/f-562.ppm" $r <<'PY' || { rm -rf "$out"; exit 1; }
import sys
import numpy as np
from PIL import Image
f = np.asarray(Image.open(sys.argv[1]).convert('RGB'), dtype=np.float64)
body, screen = f[290:350, 150:500].mean(), f[75:260, 125:425].mean()
print(sys.argv[2], 'laptop body %.1f (tru.exe 22), screen %.1f (tru.exe 58)' % (body, screen))
sys.exit(0 if body < 40 and screen >= 45 else 1)
PY
      rm -rf "$out"
    done]=] $<TARGET_FILE:ou-game>)
  set_tests_properties(game_cine_yacht_lighting PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600 ENVIRONMENT "${OU_TEST_XDG_ENV}")
  # A chapter's loading screen stays up until its opening stream runs, then fades out over it in 0.85 s (tru.exe 0x4BDD60 colour timeline +0x3B0;
  # Wine 030 / 080: gone at stream frame 23), docs/formats/CINEMATICS.md "Loading screen over the opening stream". Up to 0.72 the stream hid it at
  # once. A direct --chapter start shows it too. Confirm the skip before the macaw cue that game_cine_stream_events
  # observes at frame 245 during ordinary playback: releasing the stream must not dispatch it early.
  add_test(NAME game_cine_chapter_loading_screen COMMAND sh -c [=[
    [ -n "$OU_GAME_DIR" ] && [ -n "$DISPLAY$WAYLAND_DISPLAY" ] || exit 77
    log=$(OU_CINE_SCENE_LOG=1 OU_CINE_SKIP_AT=40 "$0" --game-dir "$OU_GAME_DIR" --renderer opengl --preset original --chapter 2 --render-hz 30 --frames 30 \
      --no-audio --no-overlay --width 160 --height 120 2>&1) || { echo "$log" | tail -n 20; exit 1; }
    echo "$log" | grep -E 'cinematic 080_tha_yacht: chapter loading screen faded out at frame (2[4-8]) ' || exit 1
    echo "$log" | awk '
      /cinematic 080_tha_yacht scene: Lara draw groups/ { scene = 1 }
      /cinematic 080_tha_yacht: scripted Jump at frame [0-9]+: prompt hidden, skip confirmed/ { skipped = ($8 + 0 < 245); print }
      /cinematic 080_tha_yacht scene: .*stream event 22 sent/ { premature = 1; print }
      END { exit !(scene && skipped && !premature) }
    ']=] $<TARGET_FILE:ou-game>)
  set_tests_properties(game_cine_chapter_loading_screen PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300 ENVIRONMENT "${OU_TEST_XDG_ENV}")
  # Lavapipe (Mesa's CPU Vulkan driver: one memory type, device-local and host-visible): ou_vk_tests, then an ou-game
  # frame of real data with FSR, under validation. 0.30.0 crashed there (a mapped allocation landed in an unmapped
  # device-local block) and FSR found no memory type (ffx ou patch 8). OU_LAVAPIPE_ICD = its ICD json; 77 = no lavapipe.
  find_file(OU_LAVAPIPE_ICD NAMES lvp_icd.json lvp_icd.x86_64.json PATHS /usr/share/vulkan/icd.d /etc/vulkan/icd.d
            NO_DEFAULT_PATH)
  add_test(NAME vulkan_lavapipe COMMAND sh -c [=[
    [ -f "$2" ] || { echo "no lavapipe ICD (OU_LAVAPIPE_ICD)"; exit 77; }
    export VK_DRIVER_FILES="$2" VK_ICD_FILENAMES="$2" SDL_VIDEO_DRIVER=offscreen OU_VK_VALIDATION=1
    out=$("$1" 2>&1); code=$?
    errors='\[vk error\]|runtime[[:blank:]]+error:|ERROR: (Address|Leak)Sanitizer'
    echo "$out" | grep -E "$errors" && exit 1
    echo "$out" | grep -E '^\[ +(OK|SKIPPED|FAILED) +\]'
    [ $code -eq 0 ] || exit 1
    [ -n "$OU_GAME_DIR" ] || exit 0
    out=$("$0" --game-dir "$OU_GAME_DIR" --renderer vulkan --level 'pc-w\l4_pool.drm' --upscaler fsr --no-audio \
            --no-movies --width 320 --height 180 --frames 5 2>&1); code=$?
    echo "$out" | grep -E "$errors" && exit 1
    echo "$out" | grep -E '^ou-game: (Vulkan|final tick|RT )|FSR'
    [ $code -eq 0 ] && echo "$out" | grep -q llvmpipe && ! echo "$out" | grep -q 'FSR off']=]
    $<TARGET_FILE:ou-game> $<TARGET_FILE:ou_vk_tests> ${OU_LAVAPIPE_ICD})
  set_tests_properties(vulkan_lavapipe PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 900 ENVIRONMENT "${OU_VK_TEST_ENV}")
  if(OU_SANITIZE)
    # Keep ICD globals and symbolized stacks visible until the leak check at process exit.
    set_property(TEST vulkan_lavapipe game_vulkan_rt_smoke APPEND PROPERTY ENVIRONMENT VK_LOADER_DISABLE_DYNAMIC_LIBRARY_UNLOADING=1)
  endif()
  add_executable(ou_ai_tests tests/test_ai.cpp)
  target_link_libraries(ou_ai_tests PRIVATE ou_game GTest::gtest_main)
  gtest_discover_tests(ou_ai_tests DISCOVERY_TIMEOUT 30)
  add_executable(ou_save_tests tests/test_save.cpp)
  target_compile_definitions(ou_save_tests PRIVATE OU_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
  target_link_libraries(ou_save_tests PRIVATE ou_save ou_render_common GTest::gtest_main)
  gtest_discover_tests(ou_save_tests DISCOVERY_TIMEOUT 60)
  add_executable(ou_progress_tests tests/test_progress.cpp src/app/game/Autopilot.cpp)
  target_link_libraries(ou_progress_tests PRIVATE ou_ui ou_game ou_save ou_audio ZLIB::ZLIB GTest::gtest_main)
  target_compile_definitions(ou_progress_tests PRIVATE OU_SOURCE_DIR="${CMAKE_SOURCE_DIR}") # docs/CHECKPOINTS.md
  gtest_discover_tests(ou_progress_tests DISCOVERY_TIMEOUT 60 PROPERTIES TIMEOUT 2400) # CheckpointRespawn/chN: a unit load per checkpoint
  add_executable(ou_gates_tests tests/test_gates.cpp src/app/game/Autopilot.cpp src/app/game/Sound.cpp)
  target_link_libraries(ou_gates_tests PRIVATE ou_game ou_save ou_ui ou_audio ou_fx ZLIB::ZLIB GTest::gtest_main)
  gtest_discover_tests(ou_gates_tests DISCOVERY_TIMEOUT 60 PROPERTIES TIMEOUT 1200)
  add_executable(ou_hud_tests tests/test_hud.cpp)
  target_link_libraries(ou_hud_tests PRIVATE ou_ui GTest::gtest_main)
  gtest_discover_tests(ou_hud_tests DISCOVERY_TIMEOUT 30)
  add_executable(ou_vehicle_tests tests/test_vehicle.cpp tests/test_boat.cpp src/app/game/Autopilot.cpp)
  target_link_libraries(ou_vehicle_tests PRIVATE ou_save GTest::gtest_main)
  target_compile_definitions(ou_vehicle_tests PRIVATE OU_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
  gtest_discover_tests(ou_vehicle_tests DISCOVERY_TIMEOUT 60 PROPERTIES TIMEOUT 900)
endif()

# ---- Render regression checks on real data + golden images (tests/golden, docs/RENDERING.md "Testing") ----------------
if(OU_BUILD_TESTS)
  add_executable(ou-golden tests/golden/ou_golden.cpp) # PNG/PPM compare, AO darkening bounds, golden (re-)bless
  target_link_libraries(ou-golden PRIVATE ZLIB::ZLIB)
  set(_rc sh ${CMAKE_SOURCE_DIR}/tests/golden/render_check.sh $<TARGET_FILE:ou-game> $<TARGET_FILE:ou-golden>
      ${CMAKE_BINARY_DIR}/render ${CMAKE_SOURCE_DIR}/tests/golden)
  # Ambient occlusion: CORTAO (GL, Vulkan) and RT AO (Vulkan) must darken l3_main_bedroom within measured bounds, and the
  # two backends must agree with CORTAO on. The parity check compares the frames the two `render_ao_*` runs leave behind.
  add_test(NAME render_ao_opengl COMMAND ${_rc} ao opengl)
  add_test(NAME render_ao_vulkan COMMAND ${_rc} ao vulkan)
  add_test(NAME render_ao_rt_vulkan COMMAND ${_rc} ao_rt)
  add_test(NAME render_ao_parity COMMAND ${_rc} ao_parity)
  set_tests_properties(render_ao_opengl PROPERTIES FIXTURES_SETUP ou_ao_gl)
  set_tests_properties(render_ao_vulkan PROPERTIES FIXTURES_SETUP ou_ao_vk)
  set_tests_properties(render_ao_parity PROPERTIES FIXTURES_REQUIRED "ou_ao_gl;ou_ao_vk")
  # Golden frames (tests/golden/NAME.png; re-bless: OU_GOLDEN_BLESS=1 ctest -R render_golden_). Explicit preset, AO,
  # water and RT settings so no default change slips through unnoticed; RT off so the goldens hold without ray queries.
  function(ou_golden name level)
    add_test(NAME render_golden_${name} COMMAND ${_rc} golden ${name} ${level} ${ARGN})
    set_tests_properties(render_golden_${name} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300 LABELS protected
                         ENVIRONMENT "${OU_VK_TEST_ENV}")
  endfunction()
  ou_golden(bedroom_original_gl l3_main_bedroom --renderer opengl --preset original --ao off)
  ou_golden(bedroom_enhanced_vk_ao_off l3_main_bedroom --renderer vulkan --preset enhanced --rt off --ao off)
  ou_golden(bedroom_enhanced_vk_ao_on l3_main_bedroom --renderer vulkan --preset enhanced --rt off --ao cortao)
  ou_golden(cliff_water_original_vk l2_cliffclimb --renderer vulkan --preset enhanced --rt off --water original)
  ou_golden(cliff_water_enhanced_vk l2_cliffclimb --renderer vulkan --preset enhanced --rt off --water enhanced)
  ou_golden(cliff_water_enhanced_gl l2_cliffclimb --renderer opengl --preset enhanced --water enhanced)
  set_tests_properties(render_ao_opengl render_ao_vulkan render_ao_rt_vulkan render_ao_parity PROPERTIES
                       SKIP_RETURN_CODE 77 TIMEOUT 300 LABELS protected ENVIRONMENT "${OU_VK_TEST_ENV}")

  # `ctest -L protected` (docs/BUILDING.md): one quick check per protected system of docs/audit/PROTECTED_SYSTEMS.md,
  # for running after every change. gtest cases run as protected_<system> filters of their test binaries.
  function(ou_protected system exe filter)
    add_test(NAME protected_${system} COMMAND $<TARGET_FILE:${exe}> --gtest_filter=${filter})
    set_tests_properties(protected_${system} PROPERTIES LABELS protected TIMEOUT 300 ENVIRONMENT "${OU_VK_TEST_ENV}")
  endfunction()
  ou_protected(sdl3_frame_clock ou_viewer_tests "FrameClock.*")
  ou_protected(fixed_step ou_game_tests "Game.SimulationIndependentOfRenderRate")
  ou_protected(jolt_physics ou_physics_tests "Physics.*")
  ou_protected(collision ou_collision_tests "Collision.*")
  ou_protected(vulkan_renderer ou_vk_tests "VulkanRenderer.*")
  ou_protected(shader_pipeline ou_shader_tests "Sm3Parser.*:Sm3Real.CharacterProgramsCompile")
  ou_protected(water ou_shader_tests "Ocean.*:WaterField.*:WaterSurface.*:SplashFluid.*")
  ou_protected(graphics_config ou_update_tests "Config.GraphicsPresets:Config.Tonemap:Config.WaterQuality")
  ou_protected(shadows_lights ou_shader_tests "OriginalShading.*")
  ou_protected(anti_lag ou_anti_lag_tests "AntiLag.*")
  ou_protected(materials ou_formats_tests "Model.MaterialStateFromBlob:Texture.*")
  ou_protected(effects ou_fx_tests "Fx.*")
  ou_protected(audio ou_audio_tests "Mixer.*")
  ou_protected(animation ou_anim_tests "Anim.*")
  ou_protected(camera_input ou_game_tests "Game.Camera*:Game.ControlBindings:Rumble.*:SelfTest.*")
  ou_protected(ui ou_progress_tests "Menus.*")
  ou_protected(hud ou_hud_tests "Hud.*")
  ou_protected(save_load ou_save_tests "Save.*:Stream.*")
  ou_protected(script_vm ou_script_tests "ScriptVm.*")
  ou_protected(cinematics ou_cine_tests "Cine.*")
  ou_protected(updater ou_update_tests "UpdateTest.*:UpdateCore.*")
  ou_protected(appimage ou_update_tests "AppImageUpdateTest.*") # + vulkan_lavapipe (skips without Mesa's lavapipe ICD)
  set_tests_properties(game_input_replay_smoke game_render_rate_smoke game_selftest_locomotion viewer_placeholder_screenshot
                       viewer_vulkan_matches_gl viewer_vulkan_matches_gl_agx vulkan_lavapipe movie_intro_screenshot
                       PROPERTIES LABELS protected)
  set_property(TEST game_input_replay_smoke game_render_rate_smoke game_vulkan_rt_smoke vulkan_lavapipe movie_intro_screenshot
               viewer_placeholder_screenshot viewer_vulkan_placeholder_screenshot viewer_vulkan_matches_gl
               viewer_vulkan_matches_gl_enhanced viewer_vulkan_matches_gl_agx APPEND PROPERTY ENVIRONMENT ${OU_TEST_XDG_ENV})
  # Keep the full-level replays isolated so parallel ctest stays inside a memory-capped scope.
  set_tests_properties(game_input_replay_smoke game_render_rate_smoke PROPERTIES RUN_SERIAL TRUE)
  if(TEST launcher_self_test)
    set_tests_properties(launcher_self_test PROPERTIES LABELS protected)
  endif()
endif()

include(GNUInstallDirs)
install(TARGETS ou-viewer ou-game ou-asset ou-import ou-sign RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
if(TARGET ou-launcher)
  install(TARGETS ou-launcher RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()
install(TARGETS ou-audio RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
# Vendored third-party licences (MIT/BSD notices must ship with the binaries; docs/hair/LICENSING.md checklist).
# FidelityFX installs its own (third_party/fidelityfx-sdk/CMakeLists.txt).
install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/openunderworld)
foreach(dep abyssal-garden cortao jolt neuralspecocean opengl-water-simulation tressfx)
  file(GLOB _lic ${CMAKE_CURRENT_SOURCE_DIR}/third_party/${dep}/LICENSE*)
  install(FILES ${_lic} DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/openunderworld/${dep})
endforeach()
install(FILES packaging/openunderworld.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES packaging/openunderworld.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
