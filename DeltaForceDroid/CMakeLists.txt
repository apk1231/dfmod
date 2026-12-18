cmake_minimum_required(VERSION 3.22)
project(dfmod C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# 体积/符号/栈帧全部收紧：ACE 的文件检测会比对 so 的段布局与符号表
set(DF_CFLAGS
    -O2
    -fvisibility=hidden
    -fno-exceptions
    -fno-rtti
    -fno-unwind-tables
    -fno-asynchronous-unwind-tables
    -fomit-frame-pointer
    -ffunction-sections
    -fdata-sections
    -fno-ident
    -DNDEBUG
)
set(CMAKE_C_FLAGS   "${CMAKE_C_FLAGS} ${DF_CFLAGS} -std=gnu11")
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} ${DF_CFLAGS} -std=gnu++20")

# --build-id=none: 不生成 .note.gnu.build-id，避免固定指纹
set(CMAKE_SHARED_LINKER_FLAGS
    "${CMAKE_SHARED_LINKER_FLAGS} -Wl,--gc-sections -Wl,--build-id=none -Wl,-s -Wl,--exclude-libs,ALL -Wl,-z,max-page-size=16384 -Wl,--no-soname")

add_library(dfmod SHARED
    src/main/cpp/main.cpp
    src/main/cpp/core/memscan.cpp
    src/main/cpp/core/elfmod.cpp
    src/main/cpp/core/hook.cpp
    src/main/cpp/core/antidetect.cpp
    src/main/cpp/core/shadow.cpp
    src/main/cpp/ue/ue.cpp
    src/main/cpp/features/aimbot.cpp
    src/main/cpp/features/recoil.cpp
    src/main/cpp/features/esp_vulkan.cpp
    src/main/cpp/features/esp_gl.cpp
    src/main/cpp/features/misc.cpp
    src/main/cpp/ui/menu.cpp
)

target_include_directories(dfmod PRIVATE src/main/cpp/include)
target_link_libraries(dfmod log android EGL GLESv2)

# 只暴露 JNI_OnLoad，其余符号全部 local
target_link_options(dfmod PRIVATE -Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/dfmod.map)

# glslangValidator 可用时生成 SPIR-V -> 启用 Vulkan ESP；否则走 GLES 路径
find_program(GLSLANG glslangValidator)
if(GLSLANG)
    add_custom_command(
        OUTPUT ${CMAKE_CURRENT_SOURCE_DIR}/src/main/cpp/include/esp_vs.spv.h
               ${CMAKE_CURRENT_SOURCE_DIR}/src/main/cpp/include/esp_fs.spv.h
        COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/tools/build_shaders.sh
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/main/cpp/shaders/esp.vert
                ${CMAKE_CURRENT_SOURCE_DIR}/src/main/cpp/shaders/esp.frag
        COMMENT "building SPIR-V headers"
    )
    add_custom_target(esp_shaders DEPENDS
        ${CMAKE_CURRENT_SOURCE_DIR}/src/main/cpp/include/esp_vs.spv.h)
    add_dependencies(dfmod esp_shaders)
    target_compile_definitions(dfmod PRIVATE DF_VK_SHADERS=1)
endif()
