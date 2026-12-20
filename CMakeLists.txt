cmake_minimum_required(VERSION 3.24)
project(SimplePathTracing LANGUAGES C CXX)

include(FetchContent)
find_package(Python3 3.7 REQUIRED COMPONENTS Interpreter)

# Source archives and all generated files stay under the build tree.
set(GLFW_BUILD_DOCS OFF)
set(GLFW_BUILD_TESTS OFF)
set(GLFW_BUILD_EXAMPLES OFF)
set(GLFW_INSTALL OFF)
FetchContent_Declare(glfw
    URL https://codeload.github.com/glfw/glfw/zip/refs/tags/3.4
    URL_HASH SHA256=a133ddc3d3c66143eba9035621db8e0bcf34dba1ee9514a9e23e96afd39fd57a)
FetchContent_Declare(glm
    URL https://codeload.github.com/g-truc/glm/zip/refs/tags/1.0.1
    URL_HASH SHA256=09c5716296787e1f7fcb87b1cbdbf26814ec1288ed6259ccd30d5d9795809fa5
    SOURCE_SUBDIR skip)
FetchContent_Declare(glad
    URL https://codeload.github.com/Dav1dde/glad/zip/refs/tags/v0.1.36
    URL_HASH SHA256=3b407840e2c3ab7896486fe7d2f0324f83f01f943b1b723e79ae4e775e63322b
    SOURCE_SUBDIR skip)
FetchContent_Declare(stb
    URL https://raw.githubusercontent.com/nothings/stb/f0569113c93ad095470c54bf34a17b36646bbbb5/stb_image_write.h
    URL_HASH SHA256=cbd5f0ad7a9cf4468affb36354a1d2338034f2c12473cf1a8e32053cb6914a05
    DOWNLOAD_NO_EXTRACT YES)
FetchContent_MakeAvailable(glfw glm glad stb)

set(loader "${CMAKE_CURRENT_BINARY_DIR}/loader")
add_custom_command(
    OUTPUT "${loader}/src/glad.c" "${loader}/include/glad/glad.h" "${loader}/include/KHR/khrplatform.h"
    COMMAND Python3::Interpreter -X utf8 -B -m glad --profile=core --api=gl=4.3
            --generator=c --extensions= --reproducible "--out-path=${loader}"
    WORKING_DIRECTORY "${glad_SOURCE_DIR}" VERBATIM)
add_library(gl_loader STATIC "${loader}/src/glad.c")
target_include_directories(gl_loader PUBLIC "${loader}/include")
target_link_libraries(gl_loader PRIVATE ${CMAKE_DL_LIBS})

add_executable(SimplePathTracing SimplePathTracing.cpp png.cpp include/camera.h include/shader.h include/renderer.h)
target_compile_features(SimplePathTracing PRIVATE cxx_std_20)
target_include_directories(SimplePathTracing PRIVATE include)
target_include_directories(SimplePathTracing SYSTEM PRIVATE "${stb_SOURCE_DIR}" "${glm_SOURCE_DIR}")
target_link_libraries(SimplePathTracing PRIVATE glfw gl_loader)
if(MSVC)
    target_compile_options(SimplePathTracing PRIVATE /utf-8 /W4 /permissive-)
endif()
set_property(DIRECTORY PROPERTY VS_STARTUP_PROJECT SimplePathTracing)

# Keep the executable runnable independently of the working directory.
set_target_properties(SimplePathTracing PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/$<CONFIG>")
set(shaders shaders/pathtracing.comp shaders/denoise.comp shaders/pathtracing.vert shaders/pathtracing.frag)
target_sources(SimplePathTracing PRIVATE ${shaders})
set(shader_dir "${CMAKE_BINARY_DIR}/bin/$<CONFIG>/shaders")
add_custom_target(copy_shaders ALL
    COMMAND ${CMAKE_COMMAND} -E make_directory "${shader_dir}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${shaders} "${shader_dir}"
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" VERBATIM)
add_dependencies(SimplePathTracing copy_shaders)

include(CTest)
if(BUILD_TESTING)
    add_test(NAME render COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/tests/render.py"
        "$<TARGET_FILE:SimplePathTracing>")
endif()

# Opt-in GPU experiments. Git history is only required for this target.
set(bench_dir "${CMAKE_BINARY_DIR}/ablation")
add_custom_target(prepare_ablation
    COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/bench/prepare.py" "${bench_dir}"
    VERBATIM)
add_executable(ablation_runner EXCLUDE_FROM_ALL bench/ablation.cpp png.cpp)
add_dependencies(ablation_runner prepare_ablation)
target_compile_features(ablation_runner PRIVATE cxx_std_20)
target_include_directories(ablation_runner PRIVATE include "${bench_dir}" "${stb_SOURCE_DIR}" "${glm_SOURCE_DIR}")
target_link_libraries(ablation_runner PRIVATE glfw gl_loader)
if(MSVC)
    target_compile_options(ablation_runner PRIVATE /utf-8)
endif()
add_custom_target(ablation
    COMMAND ablation_runner "${CMAKE_CURRENT_SOURCE_DIR}/shaders"
    COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/bench/summarize.py" "${bench_dir}"
    WORKING_DIRECTORY "${bench_dir}" VERBATIM)
