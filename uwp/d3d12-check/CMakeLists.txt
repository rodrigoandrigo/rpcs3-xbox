cmake_minimum_required(VERSION 3.28)
project(rpcs3_d3d12_check LANGUAGES CXX)
if(NOT MSVC)
    message(FATAL_ERROR "This check requires MSVC or clang-cl and the Windows SDK")
endif()
get_filename_component(RPCS3_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
include(${RPCS3_ROOT}/buildfiles/cmake/MsvcUtf8Includes.cmake)
include(${RPCS3_ROOT}/rpcs3/Emu/RSX/D3D12/Sources.cmake)
add_library(rpcs3_d3d12_check STATIC ${RPCS3_D3D12_SOURCES}
    ${RPCS3_ROOT}/rpcs3/Emu/RSX/Core/RSXRendererFactory.cpp)
target_compile_features(rpcs3_d3d12_check PRIVATE cxx_std_23)
target_compile_definitions(rpcs3_d3d12_check PRIVATE RPCS3_UWP HAVE_D3D12
    WINAPI_FAMILY=WINAPI_FAMILY_APP _WIN32_WINNT=0x0A00 NOMINMAX WIN32_LEAN_AND_MEAN
    UNICODE _UNICODE)
target_compile_options(rpcs3_d3d12_check PRIVATE /EHsc /permissive- /Zc:preprocessor /bigobj /arch:AVX2 /utf-8)
target_include_directories(rpcs3_d3d12_check PRIVATE
    ${RPCS3_ROOT} ${RPCS3_ROOT}/rpcs3 ${RPCS3_ROOT}/3rdparty
    ${RPCS3_ROOT}/3rdparty/asmjit/asmjit/src
    ${RPCS3_ROOT}/3rdparty/xxHash
    ${RPCS3_ROOT}/3rdparty/yaml-cpp/yaml-cpp/include
    ${RPCS3_ROOT}/3rdparty/cereal/include)
# This target verifies all imported translation units and the current factory
# against the real core headers under the Windows SDK APP partition. It does
# not link the emulator or claim to produce an installable UWP application.

add_executable(d3d12_presentation_test presentation_test.cpp
    ${RPCS3_ROOT}/rpcs3/Emu/RSX/D3D12/D3D12UwpPresentation.cpp)
target_compile_features(d3d12_presentation_test PRIVATE cxx_std_23)
target_compile_options(d3d12_presentation_test PRIVATE /EHsc /utf-8 /Zc:preprocessor)
target_compile_definitions(d3d12_presentation_test PRIVATE RPCS3_UWP
    WINAPI_FAMILY=WINAPI_FAMILY_APP NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
target_include_directories(d3d12_presentation_test PRIVATE ${RPCS3_ROOT} ${RPCS3_ROOT}/rpcs3)
target_link_libraries(d3d12_presentation_test PRIVATE d3d12 d3d11 d3dcompiler dxgi windowsapp)
enable_testing()
add_executable(uwp_executable_memory_test executable_memory_test.cpp)
target_compile_features(uwp_executable_memory_test PRIVATE cxx_std_20)
target_include_directories(uwp_executable_memory_test PRIVATE ${RPCS3_ROOT}/rpcs3)
target_link_libraries(uwp_executable_memory_test PRIVATE windowsapp)
add_test(NAME uwp_executable_memory COMMAND uwp_executable_memory_test)
add_executable(d3d12_blend_constants_test blend_constants_test.cpp ${RPCS3_ROOT}/rpcs3/Emu/RSX/D3D12/D3D12UwpPresentation.cpp)
target_compile_features(d3d12_blend_constants_test PRIVATE cxx_std_20)
target_include_directories(d3d12_blend_constants_test PRIVATE ${RPCS3_ROOT}/rpcs3)
target_link_libraries(d3d12_blend_constants_test PRIVATE d3d12 d3dcompiler dxgi windowsapp)
add_test(NAME d3d12_blend_constants COMMAND d3d12_blend_constants_test)
add_executable(d3d12_masked_clear_test masked_clear_test.cpp ${RPCS3_ROOT}/rpcs3/Emu/RSX/D3D12/D3D12UwpPresentation.cpp)
target_compile_features(d3d12_masked_clear_test PRIVATE cxx_std_20)
target_include_directories(d3d12_masked_clear_test PRIVATE ${RPCS3_ROOT}/rpcs3)
target_link_libraries(d3d12_masked_clear_test PRIVATE d3d12 d3dcompiler dxgi windowsapp)
add_test(NAME d3d12_masked_clear COMMAND d3d12_masked_clear_test)
add_executable(d3d12_depth_alias_test depth_alias_test.cpp ${RPCS3_ROOT}/rpcs3/Emu/RSX/D3D12/D3D12UwpPresentation.cpp)
target_compile_features(d3d12_depth_alias_test PRIVATE cxx_std_20)
target_include_directories(d3d12_depth_alias_test PRIVATE ${RPCS3_ROOT}/rpcs3)
target_link_libraries(d3d12_depth_alias_test PRIVATE d3d12 d3dcompiler dxgi windowsapp)
add_test(NAME d3d12_depth_alias COMMAND d3d12_depth_alias_test)
add_executable(d3d12_texel_conversion_test texel_conversion_test.cpp ${RPCS3_ROOT}/rpcs3/Emu/RSX/D3D12/D3D12UwpPresentation.cpp)
target_compile_features(d3d12_texel_conversion_test PRIVATE cxx_std_20)
target_include_directories(d3d12_texel_conversion_test PRIVATE ${RPCS3_ROOT}/rpcs3)
target_link_libraries(d3d12_texel_conversion_test PRIVATE d3d12 d3dcompiler dxgi windowsapp)
add_test(NAME d3d12_texel_conversion COMMAND d3d12_texel_conversion_test)
add_executable(d3d12_shader_constructor_test shader_constructor_test.cpp)
target_compile_features(d3d12_shader_constructor_test PRIVATE cxx_std_20)
target_include_directories(d3d12_shader_constructor_test PRIVATE ${RPCS3_ROOT}/rpcs3)
target_link_libraries(d3d12_shader_constructor_test PRIVATE d3dcompiler)
add_test(NAME d3d12_shader_constructor COMMAND d3d12_shader_constructor_test)
add_test(NAME d3d12_presentation COMMAND d3d12_presentation_test)

find_package(Python3 REQUIRED COMPONENTS Interpreter)
get_filename_component(MSVC_BIN "${CMAKE_CXX_COMPILER}" DIRECTORY)
find_program(MASM_EXECUTABLE ml64 HINTS "${MSVC_BIN}" REQUIRED)
set(THUNK_ASM ${CMAKE_CURRENT_BINARY_DIR}/lazy_test.asm)
set(THUNK_OBJ ${CMAKE_CURRENT_BINARY_DIR}/lazy_test.obj)
add_custom_command(OUTPUT ${THUNK_ASM}
    COMMAND ${Python3_EXECUTABLE} ${RPCS3_ROOT}/uwp/app/gen_lazy_masm.py
        ${CMAKE_CURRENT_SOURCE_DIR}/lazy_thunk_test.cpp ${THUNK_ASM}
    DEPENDS lazy_thunk_test.cpp ${RPCS3_ROOT}/uwp/app/gen_lazy_masm.py)
add_custom_command(OUTPUT ${THUNK_OBJ}
    COMMAND ${MASM_EXECUTABLE} /nologo /c /Fo${THUNK_OBJ} ${THUNK_ASM}
    DEPENDS ${THUNK_ASM} VERBATIM)
set_source_files_properties(${THUNK_OBJ} PROPERTIES GENERATED TRUE EXTERNAL_OBJECT TRUE)
add_executable(uwp_lazy_thunk_test lazy_thunk_test.cpp ${THUNK_OBJ})
add_test(NAME uwp_lazy_thunk COMMAND uwp_lazy_thunk_test)

add_executable(d3d12_guest_pages_test guest_pages_test.cpp)
target_compile_features(d3d12_guest_pages_test PRIVATE cxx_std_20)
target_include_directories(d3d12_guest_pages_test PRIVATE ${RPCS3_ROOT}/rpcs3)
add_test(NAME d3d12_guest_pages COMMAND d3d12_guest_pages_test)

add_executable(uwp_idle_timer_test idle_timer_test.cpp)
target_compile_features(uwp_idle_timer_test PRIVATE cxx_std_20)
target_compile_definitions(uwp_idle_timer_test PRIVATE RPCS3_UWP WINAPI_FAMILY=WINAPI_FAMILY_APP _WIN32_WINNT=0x0A00)
target_include_directories(uwp_idle_timer_test PRIVATE ${RPCS3_ROOT}/rpcs3)
target_link_libraries(uwp_idle_timer_test PRIVATE windowsapp)
add_test(NAME uwp_idle_timer COMMAND uwp_idle_timer_test)

add_executable(d3d12_streaming_upload_test streaming_upload_test.cpp
    ${RPCS3_ROOT}/rpcs3/Emu/RSX/D3D12/D3D12UwpPresentation.cpp)
target_compile_features(d3d12_streaming_upload_test PRIVATE cxx_std_20)
target_compile_definitions(d3d12_streaming_upload_test PRIVATE RPCS3_UWP WINAPI_FAMILY=WINAPI_FAMILY_APP _WIN32_WINNT=0x0A00 NOMINMAX)
target_include_directories(d3d12_streaming_upload_test PRIVATE ${RPCS3_ROOT}/rpcs3)
target_link_libraries(d3d12_streaming_upload_test PRIVATE d3d12 dxgi windowsapp)
add_test(NAME d3d12_streaming_upload COMMAND d3d12_streaming_upload_test)

add_executable(uwp_performance_policy_test performance_policy_test.cpp)
target_compile_features(uwp_performance_policy_test PRIVATE cxx_std_20)
target_compile_definitions(uwp_performance_policy_test PRIVATE RPCS3_UWP WINAPI_FAMILY=WINAPI_FAMILY_APP _WIN32_WINNT=0x0A00)
target_include_directories(uwp_performance_policy_test PRIVATE ${RPCS3_ROOT}/rpcs3)
target_link_libraries(uwp_performance_policy_test PRIVATE windowsapp)
add_test(NAME uwp_performance_policy COMMAND uwp_performance_policy_test)

add_executable(d3d12_vertex_range_test vertex_range_test.cpp ${RPCS3_ROOT}/rpcs3/Emu/RSX/D3D12/D3D12UwpPresentation.cpp)
target_compile_features(d3d12_vertex_range_test PRIVATE cxx_std_20)
target_include_directories(d3d12_vertex_range_test PRIVATE ${RPCS3_ROOT}/rpcs3)
target_link_libraries(d3d12_vertex_range_test PRIVATE d3d12 d3dcompiler dxgi windowsapp)
add_test(NAME d3d12_vertex_range COMMAND d3d12_vertex_range_test)
add_executable(d3d12_msaa_depth_alias_test msaa_depth_alias_test.cpp ${RPCS3_ROOT}/rpcs3/Emu/RSX/D3D12/D3D12UwpPresentation.cpp)
target_compile_features(d3d12_msaa_depth_alias_test PRIVATE cxx_std_20)
target_include_directories(d3d12_msaa_depth_alias_test PRIVATE ${RPCS3_ROOT}/rpcs3)
target_link_libraries(d3d12_msaa_depth_alias_test PRIVATE d3d12 d3dcompiler dxgi windowsapp)
add_test(NAME d3d12_msaa_depth_alias COMMAND d3d12_msaa_depth_alias_test)

add_executable(d3d12_depth_packing_test depth_packing_test.cpp)
target_compile_features(d3d12_depth_packing_test PRIVATE cxx_std_20)
target_include_directories(d3d12_depth_packing_test PRIVATE ${RPCS3_ROOT}/rpcs3)
add_test(NAME d3d12_depth_packing COMMAND d3d12_depth_packing_test)

add_executable(d3d12_pipeline_key_test pipeline_key_test.cpp)
target_compile_features(d3d12_pipeline_key_test PRIVATE cxx_std_20)
target_include_directories(d3d12_pipeline_key_test PRIVATE ${RPCS3_ROOT}/rpcs3)
add_test(NAME d3d12_pipeline_key COMMAND d3d12_pipeline_key_test)

add_executable(d3d12_menu_output_test menu_output_test.cpp ${RPCS3_ROOT}/rpcs3/Emu/RSX/D3D12/D3D12UwpPresentation.cpp)
target_compile_features(d3d12_menu_output_test PRIVATE cxx_std_20)
target_include_directories(d3d12_menu_output_test PRIVATE ${RPCS3_ROOT}/rpcs3)
target_link_libraries(d3d12_menu_output_test PRIVATE d3d12 d3dcompiler dxgi windowsapp)
add_test(NAME d3d12_menu_output COMMAND d3d12_menu_output_test)
add_executable(d3d12_resolution_scale_test resolution_scale_test.cpp ${RPCS3_ROOT}/rpcs3/Emu/RSX/D3D12/D3D12UwpPresentation.cpp)
target_compile_features(d3d12_resolution_scale_test PRIVATE cxx_std_20)
target_compile_definitions(d3d12_resolution_scale_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
target_include_directories(d3d12_resolution_scale_test PRIVATE ${RPCS3_ROOT}/rpcs3)
target_link_libraries(d3d12_resolution_scale_test PRIVATE d3d12 d3dcompiler dxgi windowsapp)
add_test(NAME d3d12_resolution_scale COMMAND d3d12_resolution_scale_test)
add_executable(d3d12_gpu_presenter_test gpu_presenter_test.cpp ${RPCS3_ROOT}/rpcs3/Emu/RSX/D3D12/D3D12UwpPresentation.cpp)
target_compile_features(d3d12_gpu_presenter_test PRIVATE cxx_std_20)
target_compile_definitions(d3d12_gpu_presenter_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
target_include_directories(d3d12_gpu_presenter_test PRIVATE ${RPCS3_ROOT}/rpcs3)
target_link_libraries(d3d12_gpu_presenter_test PRIVATE d3d11 d3d12 d3dcompiler dxgi windowsapp)
add_test(NAME d3d12_gpu_presenter COMMAND d3d12_gpu_presenter_test)

add_executable(d3d12_blit_query_test blit_query_test.cpp ${RPCS3_ROOT}/rpcs3/Emu/RSX/D3D12/D3D12UwpPresentation.cpp)
target_compile_features(d3d12_blit_query_test PRIVATE cxx_std_20)
target_compile_definitions(d3d12_blit_query_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
target_include_directories(d3d12_blit_query_test PRIVATE ${RPCS3_ROOT}/rpcs3)
target_link_libraries(d3d12_blit_query_test PRIVATE d3d12 d3dcompiler dxgi windowsapp)
add_test(NAME d3d12_blit_query COMMAND d3d12_blit_query_test)
