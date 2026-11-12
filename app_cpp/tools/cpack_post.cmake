# CPack 打包后运行（CPACK_POST_BUILD_SCRIPTS）：把 使用说明.txt 追加进 zip（中文文件名不经 CPack，见 zip_add_guide.py）
# CPACK_KARDS_* 由 CMakeLists.txt 传入（只有 CPACK_ 前缀的变量会进 CPackConfig）
# -X utf8：CI 控制台是 cp1252，不加时脚本打印中文就报错退出
if(NOT CPACK_KARDS_PYTHON)
    message(FATAL_ERROR "打包需要 Python 3（把使用说明.txt 加进 zip）")
endif()
foreach(pkg IN LISTS CPACK_PACKAGE_FILES)
    execute_process(
        COMMAND "${CPACK_KARDS_PYTHON}" -X utf8 "${CPACK_KARDS_TOOLS_DIR}/zip_add_guide.py" "${pkg}" "${CPACK_KARDS_GUIDE}"
        RESULT_VARIABLE rc)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "zip_add_guide.py 失败：${pkg}")
    endif()
endforeach()
