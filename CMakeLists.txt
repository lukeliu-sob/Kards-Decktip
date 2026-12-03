# KARDS 记牌器（KardsTip.exe）构建
#
#   app_cpp\build.cmd [release|debug|test|package]   推荐入口（自动定位 MSVC）
#   或在 VS 开发者命令行里：
#     cmake --preset release && cmake --build --preset release
#     ctest --preset release          运行 --filter-selftest
#     cpack --preset release          生成发布包 Kards-Decktip-V<版本>.zip
#
# 版本号唯一来源是下面的 VERSION；README.md 顶部“当前版本”必须与之一致（配置时检查）。
cmake_minimum_required(VERSION 3.25)
project(KardsTip VERSION 2.27 LANGUAGES CXX)

if(NOT MSVC)
    message(FATAL_ERROR "只支持 MSVC（cl.exe）")
endif()

# ---- 锁定工具链：版本来自仓库根 toolchain.ini（build.cmd / CI 也读它）
#   cl 主次版本（19.44 = MSVC 14.44）不符 → 报错；
#   补丁号与 CL_VERSION 不符 → 警告（日常开发照常，但 exe 哈希会与 CI 发版不同）；
#   环境变量 KARDS_STRICT_TOOLCHAIN=1（CI 发版）时补丁号不符也报错。
# 换工具集时 build/<preset> 里缓存了旧编译器路径，要删掉该目录重新配置。
set(_tc_file ${CMAKE_CURRENT_SOURCE_DIR}/toolchain.ini)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_tc_file})
file(STRINGS ${_tc_file} _tc_line REGEX "^CL_VERSION=")
string(REGEX REPLACE "^CL_VERSION=([0-9.]+).*" "\\1" KARDS_CL_VERSION "${_tc_line}")
if(NOT KARDS_CL_VERSION MATCHES "^([0-9]+\\.[0-9]+)\\.[0-9]+$")
    message(FATAL_ERROR "toolchain.ini 缺少 CL_VERSION=主.次.补丁")
endif()
set(_cl_major_minor ${CMAKE_MATCH_1})
if(NOT CMAKE_CXX_COMPILER_VERSION MATCHES "^${_cl_major_minor}\\.")
    message(FATAL_ERROR "编译器是 cl ${CMAKE_CXX_COMPILER_VERSION}，要求 ${_cl_major_minor}.x（见 toolchain.ini）。"
                        "用 app_cpp\\build.cmd 构建；若刚换过工具集，删除 build 下对应目录后重试")
endif()
if(NOT CMAKE_CXX_COMPILER_VERSION MATCHES "^${KARDS_CL_VERSION}(\\.|$)")
    set(_tc_msg "cl ${CMAKE_CXX_COMPILER_VERSION} 与 toolchain.ini 锁定的 ${KARDS_CL_VERSION} 补丁号不同："
                "能正常构建，但 exe 哈希会与 CI 发版的不同。对齐方法见 toolchain.ini 顶部注释")
    if("$ENV{KARDS_STRICT_TOOLCHAIN}" STREQUAL "1")
        message(FATAL_ERROR ${_tc_msg})
    else()
        message(WARNING ${_tc_msg})
    endif()
endif()
message(STATUS "cl ${CMAKE_CXX_COMPILER_VERSION}（锁定 ${KARDS_CL_VERSION}）, Windows SDK $ENV{WindowsSDKVersion}")

set(APP_DIR ${CMAKE_CURRENT_SOURCE_DIR}/app_cpp)
set(APP_VERSION_TEXT "V${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}")

# ---- 版本号：README 一致性检查 + 生成 app_version.h
file(READ ${CMAKE_CURRENT_SOURCE_DIR}/README.md _readme)
string(FIND "${_readme}" "当前版本：**${APP_VERSION_TEXT}**" _pos)
if(_pos EQUAL -1)
    message(FATAL_ERROR "README.md 顶部“当前版本”与 CMakeLists.txt 的 ${APP_VERSION_TEXT} 不一致")
endif()
set(GEN_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated)
configure_file(${APP_DIR}/app_version.h.in ${GEN_DIR}/app_version.h @ONLY)

# ---- 卡牌数据：data/*.json → card_titles.inc / card_details.inc
# .inc 已提交入库（没有 Python 也能编）；有 Python 时 json 或脚本一改就自动重新生成。
set(DATA_INC ${APP_DIR}/card_titles.inc ${APP_DIR}/card_details.inc)
find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
    add_custom_command(
        OUTPUT ${DATA_INC}
        COMMAND Python3::Interpreter ${APP_DIR}/gen_data_inc.py
        DEPENDS ${APP_DIR}/gen_data_inc.py
                ${APP_DIR}/data/cards.json
                ${APP_DIR}/data/card_details.json
                ${APP_DIR}/data/generators.json
                ${APP_DIR}/data/reserved.json
                ${APP_DIR}/data/converters.json
                ${APP_DIR}/data/unit_pool.json
                ${APP_DIR}/data/card_aliases.json
                ${APP_DIR}/data/draft_pool.json
                ${APP_DIR}/data/hq_nations.json
                ${APP_DIR}/data/import_ids.json
        WORKING_DIRECTORY ${APP_DIR}
        COMMENT "gen_data_inc.py: data/*.json -> card_titles.inc, card_details.inc"
        VERBATIM)
else()
    message(WARNING "没找到 Python 3：直接使用已提交的 .inc，修改 data/*.json 不会生效")
endif()

# ---- 可执行文件
# app_cpp/src/*.hpp 由 main.cpp 按顺序 #include（单翻译单元），列在这里只为 IDE 浏览；依赖由 /showIncludes 跟踪
file(GLOB APP_SRC_PARTS CONFIGURE_DEPENDS ${APP_DIR}/src/*.hpp)
add_executable(KardsTip WIN32
    ${APP_DIR}/main.cpp
    ${APP_DIR}/reader.hpp
    ${APP_SRC_PARTS}
    ${DATA_INC}
    ${GEN_DIR}/app_version.h)
# 显式依赖：Ninja 从 /showIncludes 记录的是相对路径，与上面自定义命令的绝对路径输出不是同一节点，
# 不加这一行时 .inc 重新生成后要到下一次构建才会重编 main.cpp
set_source_files_properties(${APP_DIR}/main.cpp PROPERTIES OBJECT_DEPENDS "${DATA_INC}")
target_include_directories(KardsTip PRIVATE ${APP_DIR} ${GEN_DIR})
target_compile_features(KardsTip PRIVATE cxx_std_17)
set_target_properties(KardsTip PROPERTIES
    CXX_EXTENSIONS OFF
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"   # /MT（Debug 为 /MTd）
    # 输出到 app_cpp/bin：运行时按 exe 所在目录的 ..\assets 找卡图（见 main.cpp exe_dir()）
    RUNTIME_OUTPUT_DIRECTORY ${APP_DIR}/bin
    RUNTIME_OUTPUT_DIRECTORY_RELEASE ${APP_DIR}/bin
    RUNTIME_OUTPUT_DIRECTORY_DEBUG ${APP_DIR}/bin
    DEBUG_POSTFIX _d)                                               # Debug 版 KardsTip_d.exe，不覆盖 Release
target_compile_definitions(KardsTip PRIVATE UNICODE _UNICODE)
target_compile_options(KardsTip PRIVATE /utf-8 /EHsc /W4 /WX)   # 警告即错误；新代码不能留 /W4 警告
target_link_options(KardsTip PRIVATE /ENTRY:wmainCRTStartup)
# 可重现构建：同源码 + 同工具链 + 同路径 → 同哈希（本地与 CI 可比对）。Debug 用增量链接，不加。
#   /Brepro  去掉 obj / exe 里的时间戳
#   同路径   MSVC 的输出受源码路径影响（路径长度会改变符号排列，/pathmap 也消不掉），
#            所以 build.cmd 总是把仓库 subst 到 K:\ 再构建
target_compile_options(KardsTip PRIVATE $<$<CONFIG:Release>:/Brepro>)
# 单翻译单元的节数超过 COFF 默认上限 65279（C1128）：Debug 早就超了（B-026），2026-11-16 起 Release 也超了（B-053），都加 /bigobj。
# /bigobj 只改 obj 格式；同源码同工具链下产物仍然可重现
target_compile_options(KardsTip PRIVATE /bigobj)
target_link_options(KardsTip PRIVATE $<$<CONFIG:Release>:/Brepro>)
target_link_libraries(KardsTip PRIVATE
    user32 gdi32 gdiplus comctl32 comdlg32 shell32 bcrypt dwmapi)

# ---- 代码索引：源码 → docs/CODEMAP.md（tools/codemap.py；与 .inc 一样入库，源码一改就随构建重新生成）
if(Python3_FOUND)
    add_custom_command(
        OUTPUT ${CMAKE_SOURCE_DIR}/docs/CODEMAP.md
        COMMAND Python3::Interpreter ${APP_DIR}/tools/codemap.py --write
        DEPENDS ${APP_DIR}/tools/codemap.py ${APP_DIR}/main.cpp ${APP_DIR}/reader.hpp ${APP_SRC_PARTS}
        COMMENT "codemap.py: 源码 -> docs/CODEMAP.md"
        VERBATIM)
    add_custom_target(codemap ALL DEPENDS ${CMAKE_SOURCE_DIR}/docs/CODEMAP.md)
endif()

# ---- 测试：信息隔离自检（不需要游戏）
enable_testing()
add_test(NAME filter_selftest COMMAND KardsTip --filter-selftest)
set_tests_properties(filter_selftest PROPERTIES FAIL_REGULAR_EXPRESSION "(^|\n)FAIL ")
# 竞技场页交互（隐藏窗口 + 窗口消息，不需要游戏，不读写本地评分文件）
add_test(NAME arena_test COMMAND KardsTip --arena-test)
set_tests_properties(arena_test PROPERTIES FAIL_REGULAR_EXPRESSION "FAIL ")
# 文档里引用的代码分节注释（`// ---- xxx`）在源码里都存在（B-055）
if(Python3_FOUND)
    add_test(NAME doc_anchors COMMAND Python3::Interpreter ${CMAKE_SOURCE_DIR}/app_cpp/tools/check_doc_anchors.py)
    # docs/CODEMAP.md 是最新的、docs/GLOSSARY.md 里的标识符都能在源码里找到
    add_test(NAME codemap COMMAND Python3::Interpreter ${CMAKE_SOURCE_DIR}/app_cpp/tools/codemap.py --check)
endif()

# ---- 发布包：Kards-Decktip-V<版本>.zip，含 exe、使用说明.txt、CHANGELOG.md 与 assets/cards
#      包名用 ASCII：GitHub 上传 Release 附件时会去掉非 ASCII 字符（“记牌器V2.8.zip”变成“V2.8.zip”）
install(TARGETS KardsTip RUNTIME DESTINATION .)
# 更新日志：随包附上，玩家不用上 GitHub 也能看历次更新
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/CHANGELOG.md DESTINATION .)
install(DIRECTORY ${APP_DIR}/assets/cards DESTINATION assets)
# 竞技场评分文件格式：随包附上，方便玩家用其他工具生成 / 迁移评分文件
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/docs/ARENA_RATINGS.md DESTINATION docs)
# 内置竞技场评分方案（只读，玩家自己的方案在 live/arena/，不随包发布）；只打包 *.json
install(DIRECTORY ${APP_DIR}/assets/arena_ratings DESTINATION assets FILES_MATCHING PATTERN "*.json")
# 使用说明.txt 不经 CPack：CPack 按本机代码页写 zip 里的文件名且不置 UTF-8 标志（中文系统写成 GBK，
# 英文系统 / CI 写不进中文），换台机器解压就乱码。打包后由 tools/zip_add_guide.py 按 UTF-8 追加；没有 Python 时不能打包
set(CPACK_POST_BUILD_SCRIPTS ${APP_DIR}/tools/cpack_post.cmake)
set(CPACK_KARDS_PYTHON "${Python3_EXECUTABLE}")     # 没找到 Python 时为空，cpack_post.cmake 报错
set(CPACK_KARDS_TOOLS_DIR "${APP_DIR}/tools")
set(CPACK_KARDS_GUIDE "${CMAKE_CURRENT_SOURCE_DIR}/使用说明.txt")
set(CPACK_GENERATOR ZIP)
set(CPACK_PACKAGE_NAME "记牌器")
set(CPACK_PACKAGE_FILE_NAME "Kards-Decktip-${APP_VERSION_TEXT}")
# zip 内不放顶层目录：CPack 写中文目录名时不置 UTF-8 标志，资源管理器解压会乱码
set(CPACK_INCLUDE_TOPLEVEL_DIRECTORY OFF)
set(CPACK_PACKAGE_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/dist)
include(CPack)
