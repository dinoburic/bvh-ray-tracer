cmake_minimum_required(VERSION 3.10)
project(BvhRayTracer LANGUAGES CXX)

set(CMAKE_CXX_STANDARD          11)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS        OFF)

# Na Linuxu/macOS-u: ako nije navedeno, gradi Release
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()

include_directories(src)

#----------------------------------------------------------------------------------------------
# SIMD: AVX2 (x86-64 only). The BVH4 box test in src/bvh4.h (--bvh bvh4-simd) uses AVX2
# intrinsics and is compiled only when __AVX2__ is defined, i.e. with /arch:AVX2 (MSVC) or
# -mavx2 (GCC/Clang). On by default on x86-64 (every computer of the team has AVX2); off on ARM
# (Apple M5), where --bvh bvh4-simd is then not available and bvh4 / binary still work.
#   cmake -B build -DENABLE_AVX2=OFF     # build without AVX2
#----------------------------------------------------------------------------------------------
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(AMD64|amd64|x86_64|x64|X86|x86|i[3-6]86)$")
    set(RT_X86 ON)
else()
    set(RT_X86 OFF)
endif()
option(ENABLE_AVX2 "Compile with AVX2 (needed for --bvh bvh4-simd)" ${RT_X86})
if(ENABLE_AVX2 AND NOT RT_X86)
    message(WARNING "ENABLE_AVX2 ignored: AVX2 exists only on x86-64 (processor: ${CMAKE_SYSTEM_PROCESSOR})")
    set(ENABLE_AVX2 OFF)
endif()
message(STATUS "AVX2: ${ENABLE_AVX2}")

# Compiler options shared by all our programs (not by GLFW).
function(rt_compile_options target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4)
    endif()
    if(ENABLE_AVX2)
        if(MSVC)
            target_compile_options(${target} PRIVATE /arch:AVX2)   # also defines __AVX2__
        else()
            target_compile_options(${target} PRIVATE -mavx2 -mfma)
        endif()
    endif()
endfunction()

add_executable(raytracer
    src/main.cc
    src/parallel_render.h
    src/make_dirs.h
    src/external/stb_image.h
    src/aabb.h
    src/bvh.h
    src/bvh4.h
    src/camera.h
    src/color.h
    src/constant_medium.h
    src/hittable.h
    src/hittable_list.h
    src/interval.h
    src/material.h
    src/perlin.h
    src/quad.h
    src/ray.h
    src/rtw_stb_image.h
    src/rtweekend.h
    src/sphere.h
    src/texture.h
    src/vec3.h
    # neon coast (scenes 11/12)
    src/capsule.h
    src/lights.h
    src/mesh.h
    src/path_tracer.h
    src/postprocess.h
    src/proc_noise.h
    src/sky.h
    src/triangle.h
    src/neon_coast/nc_city.h
    src/neon_coast/nc_core.h
    src/neon_coast/nc_materials.h
    src/neon_coast/nc_props.h
    src/neon_coast/scene_neon_coast.h
)
rt_compile_options(raytracer)

# OpenMP podrska (opcionalno, program nece padati ukoliko OpenMP ne postoji)
# macOS: Apple clang nema svoj OpenMP, a find_package ne pronalazi Homebrew libomp sam
# (`brew install libomp`), pa mu se putanje daju ovdje. Bez ovoga se build tiho pravi bez OpenMP-a.
if(APPLE AND NOT OpenMP_CXX_FLAGS)
    find_program(BREW_EXECUTABLE brew)
    if(BREW_EXECUTABLE)
        execute_process(COMMAND ${BREW_EXECUTABLE} --prefix libomp
                        OUTPUT_VARIABLE LIBOMP_PREFIX OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
        if(LIBOMP_PREFIX AND EXISTS "${LIBOMP_PREFIX}/lib/libomp.dylib")
            set(OpenMP_CXX_FLAGS "-Xpreprocessor -fopenmp -I${LIBOMP_PREFIX}/include")
            set(OpenMP_CXX_LIB_NAMES omp)
            set(OpenMP_omp_LIBRARY "${LIBOMP_PREFIX}/lib/libomp.dylib")
        endif()
    endif()
endif()
find_package(OpenMP)

if(OpenMP_CXX_FOUND)
    target_link_libraries(raytracer PRIVATE OpenMP::OpenMP_CXX)
    message(STATUS "OpenMP found: enabled")
else()
    message(WARNING "OpenMP not found: building without OpenMP")
endif()

#----------------------------------------------------------------------------------------------
# GPU (Checkpoint 6): `raytracer --mode gpu` renders the neon coast on the graphics card with
# OpenCL (src/gpu), and `interactive --mode gpu` takes its samples from the GPU. The kernels
# (src/gpu/kernels/*.cl) are compiled by the OpenCL driver when the program starts, so CMake only
# has to find the OpenCL library; their folder is passed as RT_GPU_DIR (it can also be set as an
# environment variable when the program runs).
# Without OpenCL the programs are built as before, only without --mode gpu.
#   cmake -B build -DENABLE_OPENCL=OFF   # build without the GPU version
#----------------------------------------------------------------------------------------------
option(ENABLE_OPENCL "Build the OpenCL GPU renderer (raytracer / interactive --mode gpu)" ON)
if(ENABLE_OPENCL)
    find_package(OpenCL)
endif()
set(RT_GPU_ENABLED OFF)
if(ENABLE_OPENCL AND OpenCL_FOUND)
    set(RT_GPU_ENABLED ON)
endif()

# Adds the OpenCL backend to a program (raytracer here, interactive below).
function(rt_use_gpu target)
    set(kernels
        src/gpu/kernels/common.cl
        src/gpu/kernels/geometry.cl
        src/gpu/kernels/textures.cl
        src/gpu/kernels/materials.cl
        src/gpu/kernels/sky_lights.cl
        src/gpu/kernels/path_tracer.cl)
    set_source_files_properties(${kernels} PROPERTIES HEADER_FILE_ONLY ON)
    target_sources(${target} PRIVATE
        src/gpu/opencl_render.cc
        src/gpu/gpu_render.h
        src/gpu/gpu_export.h
        src/gpu/gpu_check.h
        src/gpu/gpu_scene.h
        src/gpu/gpu_types.h
        ${kernels})
    target_link_libraries(${target} PRIVATE OpenCL::OpenCL)
    target_compile_definitions(${target} PRIVATE
        RT_HAVE_GPU=1
        CL_TARGET_OPENCL_VERSION=120
        RT_GPU_DIR="${CMAKE_CURRENT_SOURCE_DIR}/src/gpu")
    if(APPLE)
        target_compile_definitions(${target} PRIVATE CL_SILENCE_DEPRECATION)   # OpenCL is deprecated on macOS, but works
    endif()
endfunction()

if(RT_GPU_ENABLED)
    rt_use_gpu(raytracer)
    message(STATUS "OpenCL found: raytracer --mode gpu enabled")
else()
    message(STATUS "OpenCL not used: raytracer and interactive are built without --mode gpu")
endif()

# Clang automatic vectorization diagnostics (clang-cl only: the /clang: prefix is clang-cl syntax,
# GNU-style clang on Linux or Homebrew LLVM would reject it)
if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
    target_compile_options(raytracer PRIVATE
        /clang:-Rpass=loop-vectorize
        /clang:-Rpass-missed=loop-vectorize
        /clang:-Rpass-analysis=loop-vectorize
        /clang:-Rpass=slp-vectorizer
        /clang:-Rpass-missed=slp-vectorizer
    )
endif()

#----------------------------------------------------------------------------------------------
# Animation: camera fly-around of the final scene, shown in a GLFW window and saved as PNG
# frames. GLFW is taken from the system if installed (e.g. `brew install glfw`), otherwise it
# is downloaded and built automatically (needs internet on the first `cmake -B ...`).
#----------------------------------------------------------------------------------------------
option(BUILD_ANIMATION "Build the GLFW camera animation (animation)" ON)

if(BUILD_ANIMATION)
    cmake_minimum_required(VERSION 3.14)   # FetchContent_MakeAvailable

    find_package(OpenGL REQUIRED)
    find_package(Threads REQUIRED)   # animation: std::thread, interactive: std::mutex
    find_package(glfw3 3.3 QUIET)

    if(NOT glfw3_FOUND)
        message(STATUS "GLFW not found on the system, downloading GLFW 3.4")
        include(FetchContent)
        if(POLICY CMP0135)
            cmake_policy(SET CMP0135 NEW)   # timestamps of downloaded files = extraction time
        endif()
        set(GLFW_BUILD_DOCS     OFF CACHE BOOL "" FORCE)
        set(GLFW_BUILD_TESTS    OFF CACHE BOOL "" FORCE)
        set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
        set(GLFW_INSTALL        OFF CACHE BOOL "" FORCE)
        FetchContent_Declare(glfw
            URL https://github.com/glfw/glfw/releases/download/3.4/glfw-3.4.zip
        )
        FetchContent_MakeAvailable(glfw)
    endif()

    add_executable(animation
        src/animation.cc
        src/gl_display.h
        src/make_dirs.h
        src/scenes.h
        src/camera.h
        src/color.h
        src/rtweekend.h
        src/external/stb_image_write.h
    )
    target_link_libraries(animation PRIVATE glfw OpenGL::GL Threads::Threads)
    rt_compile_options(animation)

    # Interactive viewer with temporal (progressive) accumulation and reprojection.
    # --mode openmp (OpenMP, if found), sequential, or gpu (OpenCL, if found).
    add_executable(interactive
        src/interactive.cc
        src/gl_display.h
        src/make_dirs.h
        src/scenes.h
        src/camera.h
        src/color.h
        src/rtweekend.h
        src/parallel_render.h
        src/bvh4.h
        src/postprocess.h
        src/neon_coast/scene_neon_coast.h
        src/external/stb_image_write.h
    )
    target_link_libraries(interactive PRIVATE glfw OpenGL::GL Threads::Threads)
    rt_compile_options(interactive)

    if(OpenMP_CXX_FOUND)
        target_link_libraries(interactive PRIVATE OpenMP::OpenMP_CXX)
    endif()
    if(RT_GPU_ENABLED)
        rt_use_gpu(interactive)
        message(STATUS "OpenCL found: interactive --mode gpu enabled")
    endif()

    # Walkthrough of the neon coast: free flight with reprojection, denoising and a display
    # warp, all on the CPU. --mode openmp (OpenMP, if found) or sequential.
    add_executable(walkthrough
        src/walkthrough.cc
        src/walk/walk_camera.h
        src/walk/walk_hud.h
        src/walk/walk_render.h
        src/gl_display.h
        src/make_dirs.h
        src/parallel_render.h
        src/bvh4.h
        src/path_tracer.h
        src/postprocess.h
        src/neon_coast/scene_neon_coast.h
        src/external/stb_image_write.h
    )
    target_link_libraries(walkthrough PRIVATE glfw OpenGL::GL Threads::Threads)
    rt_compile_options(walkthrough)

    if(OpenMP_CXX_FOUND)
        target_link_libraries(walkthrough PRIVATE OpenMP::OpenMP_CXX)
    endif()
endif()
