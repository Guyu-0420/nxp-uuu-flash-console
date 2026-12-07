cmake_minimum_required(VERSION 3.21)
project(uuu-flash-console LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)

# 无界面中心机服务端只需 Network；GUI 另需 Widgets / SerialPort。
# Linux 上缺少 OpenGL 开发库时，Widgets 找不到也能编译无界面服务端。
find_package(Qt6 6.5 REQUIRED COMPONENTS Network Concurrent)
find_package(Qt6 6.5 QUIET COMPONENTS Widgets SerialPort)
if(TARGET Qt6::Widgets AND TARGET Qt6::SerialPort)
    set(UVS_GUI ON)
else()
    set(UVS_GUI OFF)
    message(STATUS "未找到 Qt Widgets / SerialPort：只构建无界面中心机 uuu-release-server。")
endif()

file(GLOB UVS_CHIP_CFGS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/config/*-config.cfg")

# 面向用户的说明：随程序打包到 exe 同目录的 docs/，界面菜单「脚本写法说明」直接打开。
# 随程序打包到 exe 同目录的 presets/：客户自定义脚本的示例与落点。
file(GLOB UVS_PRESETS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/presets/*.uuu" "${CMAKE_CURRENT_SOURCE_DIR}/presets/*.lst")

set(UVS_USER_DOCS
    "${CMAKE_CURRENT_SOURCE_DIR}/docs/使用手册.md"
    "${CMAKE_CURRENT_SOURCE_DIR}/docs/uuu功能说明.md"
    "${CMAKE_CURRENT_SOURCE_DIR}/docs/自定义脚本说明.md"
)

function(uvs_copy_configs target)
    # 每芯片 cfg 复制到 exe 同目录的 config/ 子目录（与仓库布局一致）。
    # config.ini 只在目标不存在时复制，避免每次构建把用户在界面里改过的设置覆盖回模板。
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory
            "$<TARGET_FILE_DIR:${target}>/config"
        COMMAND ${CMAKE_COMMAND}
            "-DSRC=${CMAKE_CURRENT_SOURCE_DIR}/config.ini"
            "-DDST=$<TARGET_FILE_DIR:${target}>/config.ini"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/copy_if_absent.cmake"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${UVS_CHIP_CFGS}
            "$<TARGET_FILE_DIR:${target}>/config"
        COMMAND_EXPAND_LISTS
        COMMAND ${CMAKE_COMMAND} -E make_directory
            "$<TARGET_FILE_DIR:${target}>/docs"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${UVS_USER_DOCS}
            "$<TARGET_FILE_DIR:${target}>/docs"
        COMMAND_EXPAND_LISTS
        # 先清掉旧副本：预设改名/删除后，exe 同目录不再残留过时脚本。
        COMMAND ${CMAKE_COMMAND} -E rm -rf
            "$<TARGET_FILE_DIR:${target}>/presets"
        COMMAND ${CMAKE_COMMAND} -E make_directory
            "$<TARGET_FILE_DIR:${target}>/presets"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${UVS_PRESETS}
            "$<TARGET_FILE_DIR:${target}>/presets"
        COMMAND_EXPAND_LISTS
    )
endfunction()

if(UVS_GUI)
add_executable(uuu-flash-console
    src/main.cpp
    src/config/AppConfig.h
    src/config/AppConfig.cpp
    src/config/FlashPreset.h
    src/config/FlashPreset.cpp
    src/task/TaskRecord.h
    src/task/BspPackage.h
    src/task/BspPackage.cpp
    src/task/PartitionTable.h
    src/task/PartitionTable.cpp
    src/task/BspExtractor.h
    src/task/BspExtractor.cpp
    src/task/TaskManager.h
    src/task/TaskManager.cpp
    src/uuu/OutputParser.h
    src/uuu/OutputParser.cpp
    src/uuu/UUUAdapter.h
    src/uuu/UUUAdapter.cpp
    src/uuu/ScriptBuilder.h
    src/uuu/ScriptBuilder.cpp
    src/uuu/ScriptPreset.h
    src/uuu/ScriptPreset.cpp
    src/serial/SerialConsole.h
    src/serial/SerialConsole.cpp
    src/api/ReleaseHttpServer.cpp
    src/api/ReleaseHttpServer.h
    src/gui/ReleaseApiPanel.cpp
    src/gui/ReleaseApiPanel.h
    src/api/FlashApiServer.h
    src/api/FlashApiServer.cpp
    src/gui/AppIcon.h
    src/gui/AppIcon.cpp
    src/gui/DropZone.h
    src/gui/DropZone.cpp
    src/task/ReleaseStore.cpp
    src/gui/ReleasePanel.cpp
    src/gui/ReleasePanel.h
    src/gui/MainWindow.h
    src/gui/MainWindow.cpp
    src/gui/TaskHistoryDialog.h
    src/gui/TaskHistoryDialog.cpp
)

target_include_directories(uuu-flash-console PRIVATE src)
target_link_libraries(uuu-flash-console PRIVATE Qt6::Network Qt6::Widgets Qt6::SerialPort Qt6::Concurrent)

uvs_copy_configs(uuu-flash-console)
endif()

if(UVS_GUI)
# uuu.exe 随程序打包：程序启动时会在自己所在目录找 uuu.exe，所以发布包必须把它放在 exe 同目录。
# 优先用 -DUUU_EXE=<路径> 指定；否则依次查 third_party/uuu/uuu.exe 和 UUU_PATH 环境变量。找不到只警告，不影响编译。
set(UUU_EXE "" CACHE FILEPATH "随程序打包的 uuu.exe 路径（留空则自动查找）")
if(NOT UUU_EXE)
    foreach(candidate IN ITEMS
            "${CMAKE_CURRENT_SOURCE_DIR}/third_party/uuu/uuu.exe"
            "$ENV{UUU_PATH}")
        if(candidate AND EXISTS "${candidate}")
            set(UUU_EXE "${candidate}")
            break()
        endif()
    endforeach()
endif()

if(UUU_EXE AND EXISTS "${UUU_EXE}")
    add_custom_command(TARGET uuu-flash-console POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${UUU_EXE}"
            "$<TARGET_FILE_DIR:uuu-flash-console>"
    )
else()
    message(WARNING
        "未找到 uuu.exe：请放到 third_party/uuu/uuu.exe，或用 -DUUU_EXE=<路径> 指定；"
        "发布包需把 uuu.exe 与 uuu-flash-console.exe 放在同一目录（也可在界面用菜单「下载 UUU」获取）。")
endif()

# 打包：cmake --install 把 exe、配置与 uuu.exe 装到同一目录。
install(TARGETS uuu-flash-console RUNTIME DESTINATION .)
install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/config.ini" DESTINATION .)
install(FILES ${UVS_USER_DOCS} DESTINATION docs)
# 预置的启动分区文件（Image / DTB）随程序发布，供「更新启动分区文件」直接选用。
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/assets/flash")
    install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/assets/flash" DESTINATION assets)
endif()
if(UVS_CHIP_CFGS)
    install(FILES ${UVS_CHIP_CFGS} DESTINATION config)
endif()
if(UUU_EXE AND EXISTS "${UUU_EXE}")
    install(FILES "${UUU_EXE}" DESTINATION .)
endif()
endif()

# 无界面中心机：只依赖 Qt Core / Network，可在 Linux 上直接编译运行（无需 Widgets / OpenGL）。
# 与带界面的「中心机分发」页共用同一套 ReleaseHttpServer / ReleaseStore。
add_executable(uuu-release-server
    src/server/main.cpp
    src/api/ReleaseHttpServer.cpp
    src/api/ReleaseHttpServer.h
    src/task/ReleaseStore.cpp
    src/task/ReleaseStore.h
)
target_include_directories(uuu-release-server PRIVATE src)
target_link_libraries(uuu-release-server PRIVATE Qt6::Core Qt6::Network)
install(TARGETS uuu-release-server RUNTIME DESTINATION .)

if(MSVC AND UVS_GUI)
    target_compile_options(uuu-flash-console PRIVATE /utf-8)
endif()

if(WIN32)
    if(UVS_GUI)
        set_target_properties(uuu-flash-console PROPERTIES WIN32_EXECUTABLE TRUE)
        target_sources(uuu-flash-console PRIVATE assets/app.rc)
    endif()

    # Windows 运行时依赖：清理 build 目录后重新构建也能直接运行，避免「找不到 DLL」弹窗。
    if(MINGW)
        get_filename_component(UVS_MINGW_BIN_DIR "${CMAKE_CXX_COMPILER}" DIRECTORY)
        set(UVS_MINGW_RUNTIME_DLLS
            "${UVS_MINGW_BIN_DIR}/libgcc_s_seh-1.dll"
            "${UVS_MINGW_BIN_DIR}/libstdc++-6.dll"
            "${UVS_MINGW_BIN_DIR}/libwinpthread-1.dll"
        )
    endif()

    function(uvs_copy_runtime_dlls target)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                $<TARGET_RUNTIME_DLLS:${target}>
                ${UVS_MINGW_RUNTIME_DLLS}
                "$<TARGET_FILE_DIR:${target}>"
            COMMAND_EXPAND_LISTS
        )
    endfunction()

    uvs_copy_runtime_dlls(uuu-release-server)
    if(UVS_GUI)
        uvs_copy_runtime_dlls(uuu-flash-console)
    endif()

    if(UVS_GUI)
        # Qt 的 DLL 与插件（platforms/qwindows.dll 等）用官方 windeployqt 部署。
        find_program(WINDEPLOYQT_EXECUTABLE windeployqt
            HINTS "${Qt6_DIR}/../../../bin")
        if(WINDEPLOYQT_EXECUTABLE)
            add_custom_command(TARGET uuu-flash-console POST_BUILD
                COMMAND "${WINDEPLOYQT_EXECUTABLE}"
                    --no-translations --no-system-d3d-compiler --no-opengl-sw
                    "$<TARGET_FILE:uuu-flash-console>"
            )
        endif()
    endif()
endif()

include(CTest)
if(BUILD_TESTING AND UVS_GUI)
    find_package(Qt6 6.5 REQUIRED COMPONENTS Test)

    add_executable(release-http-tests tests/ReleaseHttpTest.cpp
        src/api/ReleaseHttpServer.cpp src/task/ReleaseStore.cpp)
    target_include_directories(release-http-tests PRIVATE src)
    target_link_libraries(release-http-tests PRIVATE Qt6::Test Qt6::Network)
    add_test(NAME release-http-tests COMMAND release-http-tests)
    if(WIN32)
        uvs_copy_runtime_dlls(release-http-tests)
    endif()

    add_executable(operation-scope-tests
        tests/OperationScopeTest.cpp src/api/FlashApiServer.cpp src/task/TaskManager.cpp
        src/config/AppConfig.cpp src/task/PartitionTable.cpp src/uuu/OutputParser.cpp
        src/uuu/UUUAdapter.cpp)
    target_include_directories(operation-scope-tests PRIVATE src)
    target_link_libraries(operation-scope-tests PRIVATE Qt6::Test Qt6::Network)
    add_test(NAME operation-scope-tests COMMAND operation-scope-tests)
    if(WIN32)
        uvs_copy_runtime_dlls(operation-scope-tests)
    endif()

    add_executable(release-store-tests tests/ReleaseStoreTest.cpp src/task/ReleaseStore.cpp)
    target_include_directories(release-store-tests PRIVATE src)
    target_link_libraries(release-store-tests PRIVATE Qt6::Test)
    add_test(NAME release-store-tests COMMAND release-store-tests)
    if(WIN32)
        uvs_copy_runtime_dlls(release-store-tests)
    endif()

    add_executable(output-parser-tests
        tests/OutputParserTest.cpp
        src/task/TaskRecord.h
        src/uuu/OutputParser.h
        src/uuu/OutputParser.cpp
    )
    target_include_directories(output-parser-tests PRIVATE src)
    target_link_libraries(output-parser-tests PRIVATE Qt6::Test)
    add_test(NAME output-parser-tests COMMAND output-parser-tests)
    if(WIN32)
        uvs_copy_runtime_dlls(output-parser-tests)
    endif()

    add_executable(bsp-package-tests
        tests/BspPackageTest.cpp
        src/task/BspPackage.h
        src/task/BspPackage.cpp
    )
    target_include_directories(bsp-package-tests PRIVATE src)
    target_link_libraries(bsp-package-tests PRIVATE Qt6::Test)
    add_test(NAME bsp-package-tests COMMAND bsp-package-tests)
    if(WIN32)
        uvs_copy_runtime_dlls(bsp-package-tests)
    endif()
    add_executable(flash-preset-tests
        tests/FlashPresetTest.cpp
        src/config/FlashPreset.h
        src/config/FlashPreset.cpp
    )
    target_include_directories(flash-preset-tests PRIVATE src)
    target_link_libraries(flash-preset-tests PRIVATE Qt6::Test)
    add_test(NAME flash-preset-tests COMMAND flash-preset-tests)
    if(WIN32)
        uvs_copy_runtime_dlls(flash-preset-tests)
    endif()

    add_executable(partition-table-tests
        tests/PartitionTableTest.cpp
        src/task/PartitionTable.h
        src/task/PartitionTable.cpp
    )
    target_include_directories(partition-table-tests PRIVATE src)
    target_link_libraries(partition-table-tests PRIVATE Qt6::Test)
    add_test(NAME partition-table-tests COMMAND partition-table-tests)
    if(WIN32)
        uvs_copy_runtime_dlls(partition-table-tests)
    endif()

    add_executable(script-builder-tests
        tests/ScriptBuilderTest.cpp
        src/uuu/ScriptBuilder.h
        src/uuu/ScriptBuilder.cpp
    )
    target_include_directories(script-builder-tests PRIVATE src)
    target_link_libraries(script-builder-tests PRIVATE Qt6::Test)
    add_test(NAME script-builder-tests COMMAND script-builder-tests)
    if(WIN32)
        uvs_copy_runtime_dlls(script-builder-tests)
    endif()

    # 验证用：渲染 presets/ 全部预设，供 `uuu -dry` 干跑。
    add_executable(script-preset-render
        tests/RenderPresets.cpp
        src/uuu/ScriptPreset.h
        src/uuu/ScriptPreset.cpp
    )
    target_include_directories(script-preset-render PRIVATE src)
    target_link_libraries(script-preset-render PRIVATE Qt6::Core)
    if(WIN32)
        uvs_copy_runtime_dlls(script-preset-render)
    endif()

    add_executable(script-preset-tests
        tests/ScriptPresetTest.cpp
        src/uuu/ScriptPreset.h
        src/uuu/ScriptPreset.cpp
    )
    target_include_directories(script-preset-tests PRIVATE src)
    target_compile_definitions(script-preset-tests PRIVATE
        PRESET_DIR="${CMAKE_CURRENT_SOURCE_DIR}/presets")
    target_link_libraries(script-preset-tests PRIVATE Qt6::Test)
    add_test(NAME script-preset-tests COMMAND script-preset-tests)
    if(WIN32)
        uvs_copy_runtime_dlls(script-preset-tests)
    endif()

    add_executable(verify-script-tests
        tests/VerifyScriptTest.cpp
        src/task/VerifyScript.h
        src/task/TaskRecord.h
    )
    target_include_directories(verify-script-tests PRIVATE src)
    target_link_libraries(verify-script-tests PRIVATE Qt6::Test)
    add_test(NAME verify-script-tests COMMAND verify-script-tests)
    if(WIN32)
        uvs_copy_runtime_dlls(verify-script-tests)
    endif()

    add_executable(app-config-tests
        tests/AppConfigTest.cpp
        src/config/AppConfig.h
        src/config/AppConfig.cpp
    )
    target_include_directories(app-config-tests PRIVATE src)
    target_link_libraries(app-config-tests PRIVATE Qt6::Test)
    add_test(NAME app-config-tests COMMAND app-config-tests)
    uvs_copy_configs(app-config-tests)
    if(WIN32)
        uvs_copy_runtime_dlls(app-config-tests)
    endif()

    add_executable(serial-console-tests
        tests/SerialConsoleTest.cpp
        src/serial/SerialConsole.h
        src/serial/SerialConsole.cpp
    )
    target_include_directories(serial-console-tests PRIVATE src)
    target_link_libraries(serial-console-tests PRIVATE Qt6::Test Qt6::SerialPort)
    add_test(NAME serial-console-tests COMMAND serial-console-tests)
    if(WIN32)
        uvs_copy_runtime_dlls(serial-console-tests)
    endif()
endif()
