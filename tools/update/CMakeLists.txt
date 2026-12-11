# Monthly unattended update (docs/MONTHLY-UPDATE.md). Window-less so the
# scheduled task never flashes a console. Ranker/patch verification needs the
# Cassotis build; the default build still exports statistics and reports.
add_executable(ZiliuUpdate WIN32 update_main.cpp)
target_link_libraries(ZiliuUpdate PRIVATE ziliu_usage_export ziliu_core bcrypt)
if(ZILIU_ENABLE_CASSOTIS)
  target_link_libraries(ZiliuUpdate PRIVATE ziliu_cassotis_engine)
  target_compile_definitions(ZiliuUpdate PRIVATE ZILIU_UPDATE_CASSOTIS=1)
  add_dependencies(ZiliuUpdate ziliu_stage_cassotis_runtime)
endif()
ziliu_configure_target(ZiliuUpdate)
ziliu_add_version_resource(ZiliuUpdate "Ziliu monthly update" "ZiliuUpdate.exe" VFT_APP)
add_custom_command(TARGET ZiliuUpdate POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:ZiliuUpdate>/eval"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
          "${PROJECT_SOURCE_DIR}/data/eval/ziliu-eval-v1.tsv"
          "$<TARGET_FILE_DIR:ZiliuUpdate>/eval/ziliu-eval-v1.tsv"
  VERBATIM)
