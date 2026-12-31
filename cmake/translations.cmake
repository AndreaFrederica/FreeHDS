# All firmware and host targets compiling language.c share one read-only pool.
set(ui_dir "${CMAKE_CURRENT_LIST_DIR}/../src/ui")
set(pool_header "${CMAKE_CURRENT_BINARY_DIR}/translation_pool.h")
set(pool_script "${CMAKE_CURRENT_LIST_DIR}/../tools/translation_pool.py")
add_custom_command(OUTPUT "${pool_header}"
  COMMAND Python3::Interpreter "${pool_script}" "${ui_dir}/zh_cn.inc" "${pool_header}"
  DEPENDS "${pool_script}" "${ui_dir}/zh_cn.inc" "${ui_dir}/hanzi.inc" VERBATIM)
set_source_files_properties("${ui_dir}/language.c" PROPERTIES
  OBJECT_DEPENDS "${pool_header}" INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
