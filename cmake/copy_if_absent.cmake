# 仅在目标文件不存在时拷贝：用于发布 config.ini 模板而不覆盖用户已改过的设置。
if(NOT EXISTS "${DST}")
    file(COPY_FILE "${SRC}" "${DST}")
endif()
