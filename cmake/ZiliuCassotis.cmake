# The official Windows front-end host is not compatible with this protocol.
# Stage only a prepared native headless bundle, never an installed Cassotis IME.
set(ZILIU_CASSOTIS_RUNTIME_DIR "${PROJECT_SOURCE_DIR}/.cache/cassotis/windows-runtime"
    CACHE PATH "Prepared native Ziliu Cassotis runtime")
foreach(asset IN ITEMS ZiliuCassotisHost.exe dict_sc.db dict_tc.db
                       cassotis_pinyin_transformer_ort.dll onnxruntime.dll onnxruntime_providers_shared.dll
                       sqlite3.dll
                       char_lm/char_lm.onnx char_lm/char_lm_vocab.bin
                       char_lm/pinyin_readings.json char_lm/runtime_manifest.json)
  if(NOT EXISTS "${ZILIU_CASSOTIS_RUNTIME_DIR}/${asset}")
    message(FATAL_ERROR "Incomplete native Cassotis bundle: missing ${asset} in ${ZILIU_CASSOTIS_RUNTIME_DIR}")
  endif()
endforeach()

add_library(ziliu_cassotis_engine STATIC "${PROJECT_SOURCE_DIR}/src/cassotis/cassotis_engine.cpp"
  "${PROJECT_SOURCE_DIR}/src/cassotis/cassotis_update.cpp")
target_include_directories(ziliu_cassotis_engine PUBLIC "${PROJECT_SOURCE_DIR}/src/cassotis")
target_link_libraries(ziliu_cassotis_engine PUBLIC ziliu_core)
ziliu_configure_target(ziliu_cassotis_engine)
target_link_libraries(ZiliuBroker PRIVATE ziliu_cassotis_engine)
target_compile_definitions(ZiliuBroker PRIVATE ZILIU_ENABLE_CASSOTIS=1)
add_custom_target(ziliu_stage_cassotis_runtime
  COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
          "${ZILIU_CASSOTIS_RUNTIME_DIR}" "$<TARGET_FILE_DIR:ZiliuBroker>/cassotis"
  COMMENT "Staging the verified native Cassotis runtime"
  VERBATIM)
add_dependencies(ZiliuBroker ziliu_stage_cassotis_runtime)
