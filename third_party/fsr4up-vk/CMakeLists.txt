# AMD FSR 4.1.2 upscaling, Full INT8 network (README.md): a provider linked into ou_ffx. The shaders and the network's
# weights come out of AMD's Vulkan upscaler DLL at build time; the DLL itself is never loaded or shipped.
# Sets OU_HAS_FSR4 in the parent scope.
option(OU_FSR4 "Build AMD FSR 4.1.2 INT8 (downloads AMD's 36 MB upscaler DLL as build-time data)" ON)
set(OU_HAS_FSR4 OFF PARENT_SCOPE)
if(NOT OU_FSR4)
  return()
endif()

include(FetchContent)
FetchContent_Declare(ou_fsr4_dll
  URL https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/raw/v2.4.0/Kits/FidelityFX/signedbin/amd_fidelityfx_upscaler_vk.dll
  URL_HASH SHA256=4a7e895af6e0b615d40a84d59eb8c2b1054ad91cdd0c739567940270d51bdab7
  DOWNLOAD_NO_EXTRACT TRUE)
FetchContent_MakeAvailable(ou_fsr4_dll)
set(dll ${ou_fsr4_dll_SOURCE_DIR}/amd_fidelityfx_upscaler_vk.dll)

find_package(Python3 REQUIRED COMPONENTS Interpreter)
find_package(Vulkan REQUIRED)
enable_language(ASM)
set(gen ${CMAKE_CURRENT_BINARY_DIR}/gen)
set(tools ${CMAKE_CURRENT_SOURCE_DIR}/tools)
add_custom_command(OUTPUT ${gen}/assets.bin ${gen}/assets_gen.h
  COMMAND ${Python3_EXECUTABLE} -B -I ${tools}/setup.py --dll ${dll} --out ${gen}
  DEPENDS ${dll} ${tools}/setup.py ${tools}/reflect.py ${tools}/carve.py ${CMAKE_CURRENT_SOURCE_DIR}/data/model.json
  COMMENT "FSR 4.1.2 INT8: shaders and weights from AMD's DLL" VERBATIM)

set(sdk ${CMAKE_CURRENT_SOURCE_DIR}/../fidelityfx-sdk)
add_library(ou_fsr4 STATIC src/fsr4up.cpp src/assets.S ${gen}/assets_gen.h)
set_source_files_properties(src/assets.S PROPERTIES OBJECT_DEPENDS ${gen}/assets.bin)
target_include_directories(ou_fsr4 PRIVATE ${sdk} ${gen})
target_compile_definitions(ou_fsr4 PRIVATE FFX_BACKEND_VK FFX_UPSCALER)
target_compile_options(ou_fsr4 PRIVATE $<$<COMPILE_LANGUAGE:ASM>:-Wa,-I${gen}>
  "$<$<COMPILE_LANGUAGE:CXX>:-w;-ffp-contract=off;SHELL:-include ${sdk}/ou/ffx_compat.h>")
target_link_libraries(ou_fsr4 PRIVATE Vulkan::Vulkan)
target_link_libraries(ou_ffx PRIVATE ou_fsr4)
target_compile_definitions(ou_ffx PRIVATE OU_HAS_FSR4=1)
install(FILES LICENSE THIRD_PARTY_NOTICES.md README.md DESTINATION share/licenses/openunderworld/fsr4up-vk)
set(OU_HAS_FSR4 ON PARENT_SCOPE)
