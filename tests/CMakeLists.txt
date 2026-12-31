add_executable(ziliu_core_tests core_tests.cpp)
target_link_libraries(ziliu_core_tests PRIVATE ziliu_core)
ziliu_configure_target(ziliu_core_tests)

add_test(NAME ziliu_core_tests COMMAND ziliu_core_tests)

add_executable(ziliu_dictionary_epoch_tests dictionary_epoch_tests.cpp)
target_link_libraries(ziliu_dictionary_epoch_tests PRIVATE ziliu_core)
ziliu_configure_target(ziliu_dictionary_epoch_tests)
add_test(NAME ziliu_dictionary_epoch_tests COMMAND ziliu_dictionary_epoch_tests)

add_executable(ziliu_tsf_commit_caret_tests tsf_commit_caret_tests.cpp)
ziliu_configure_target(ziliu_tsf_commit_caret_tests)
add_test(NAME ziliu_tsf_commit_caret_tests COMMAND ziliu_tsf_commit_caret_tests)

add_executable(ziliu_tsf_switch_key_tests tsf_switch_key_tests.cpp)
ziliu_configure_target(ziliu_tsf_switch_key_tests)
add_test(NAME ziliu_tsf_switch_key_tests COMMAND ziliu_tsf_switch_key_tests)

add_executable(ziliu_tsf_input_privacy_tests tsf_input_privacy_tests.cpp)
target_link_libraries(ziliu_tsf_input_privacy_tests PRIVATE ole32 oleaut32 uuid)
ziliu_configure_target(ziliu_tsf_input_privacy_tests)
add_test(NAME ziliu_tsf_input_privacy_tests COMMAND ziliu_tsf_input_privacy_tests)

add_executable(ziliu_tsf_left_context_tests tsf_left_context_tests.cpp)
target_link_libraries(ziliu_tsf_left_context_tests PRIVATE ole32 uuid)
ziliu_configure_target(ziliu_tsf_left_context_tests)
add_test(NAME ziliu_tsf_left_context_tests COMMAND ziliu_tsf_left_context_tests)

# The real text service against an in-memory text store and Broker. In its own
# directory: beside ZiliuBroker.exe the service would launch that program.
add_executable(ziliu_tsf_typing_trace_tests tsf_typing_trace_tests.cpp
  ../src/tsf/src/text_service.cpp ../src/tsf/src/language_bar_button.cpp)
target_include_directories(ziliu_tsf_typing_trace_tests
  PRIVATE ../src/tsf/include ../src/ipc/include)
target_link_libraries(ziliu_tsf_typing_trace_tests
  PRIVATE ziliu_core ziliu_ui ole32 oleaut32 shell32 uuid)
set_target_properties(ziliu_tsf_typing_trace_tests PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/test-bin")
ziliu_configure_target(ziliu_tsf_typing_trace_tests)
add_test(NAME ziliu_tsf_typing_trace_tests
         COMMAND ziliu_tsf_typing_trace_tests "${CMAKE_BINARY_DIR}/test-state/typing-trace")
set_tests_properties(ziliu_tsf_typing_trace_tests PROPERTIES TIMEOUT 60)

# A deliberately manual, visible host fixture for guest-only privacy acceptance.
# It is excluded from normal builds and is not part of the product/package payload.
add_executable(ziliu_alpha_input_scope_host WIN32 EXCLUDE_FROM_ALL alpha_input_scope_host.cpp)
target_link_libraries(ziliu_alpha_input_scope_host PRIVATE ole32 uuid)
ziliu_configure_target(ziliu_alpha_input_scope_host)

add_executable(ziliu_tsf_startup_key_queue_tests tsf_startup_key_queue_tests.cpp)
ziliu_configure_target(ziliu_tsf_startup_key_queue_tests)
add_test(NAME ziliu_tsf_startup_key_queue_tests COMMAND ziliu_tsf_startup_key_queue_tests)

add_executable(ziliu_ui_preview_window_tests ui_preview_window_tests.cpp ../src/settings/app.manifest)
target_link_libraries(ziliu_ui_preview_window_tests PRIVATE ziliu_ui)
ziliu_configure_target(ziliu_ui_preview_window_tests)
add_test(NAME ziliu_ui_preview_window_tests COMMAND ziliu_ui_preview_window_tests)
set_tests_properties(ziliu_ui_preview_window_tests PROPERTIES TIMEOUT 20)

add_executable(ziliu_ui_mode_indicator_tests ui_mode_indicator_tests.cpp)
target_link_libraries(ziliu_ui_mode_indicator_tests PRIVATE ziliu_ui ole32)
ziliu_configure_target(ziliu_ui_mode_indicator_tests)
add_test(NAME ziliu_ui_mode_indicator_tests COMMAND ziliu_ui_mode_indicator_tests)

add_executable(ziliu_ui_symbol_fonts_tests ui_symbol_fonts_tests.cpp)
target_link_libraries(ziliu_ui_symbol_fonts_tests PRIVATE dwrite gdi32)
ziliu_configure_target(ziliu_ui_symbol_fonts_tests)
add_test(NAME ziliu_ui_symbol_fonts_tests
         COMMAND ziliu_ui_symbol_fonts_tests
                 "${PROJECT_SOURCE_DIR}/data/symbols/lua/ziliu_symbols_data.txt"
                 "${PROJECT_SOURCE_DIR}/data/symbols/lua/ziliu_symbols_emoji.txt")

add_executable(ziliu_ui_native_candidate_geometry_tests ui_native_candidate_geometry_tests.cpp)
target_link_libraries(ziliu_ui_native_candidate_geometry_tests PRIVATE d2d1 dwrite ole32 windowscodecs)
ziliu_configure_target(ziliu_ui_native_candidate_geometry_tests)
add_test(NAME ziliu_ui_native_candidate_geometry_tests COMMAND ziliu_ui_native_candidate_geometry_tests)

add_executable(ziliu_ui_sogou_horizontal_layout_tests ui_sogou_horizontal_layout_tests.cpp)
ziliu_configure_target(ziliu_ui_sogou_horizontal_layout_tests)
add_test(NAME ziliu_ui_sogou_horizontal_layout_tests COMMAND ziliu_ui_sogou_horizontal_layout_tests)

add_executable(ziliu_ui_overlay_layout_tests ui_overlay_layout_tests.cpp)
ziliu_configure_target(ziliu_ui_overlay_layout_tests)

add_test(
  NAME ziliu_ui_overlay_layout_tests
  COMMAND ziliu_ui_overlay_layout_tests)

add_executable(ziliu_ui_coordinate_space_tests ui_coordinate_space_tests.cpp)
ziliu_configure_target(ziliu_ui_coordinate_space_tests)

add_test(
  NAME ziliu_ui_coordinate_space_tests
  COMMAND ziliu_ui_coordinate_space_tests)

add_executable(ziliu_ui_sogou_gdi_raster_scale_tests ui_sogou_gdi_raster_scale_tests.cpp)
target_link_libraries(ziliu_ui_sogou_gdi_raster_scale_tests PRIVATE gdi32)
ziliu_configure_target(ziliu_ui_sogou_gdi_raster_scale_tests)

add_test(
  NAME ziliu_ui_sogou_gdi_raster_scale_tests
  COMMAND ziliu_ui_sogou_gdi_raster_scale_tests)

add_executable(ziliu_ui_sogou_bitmap_patch_tests ui_sogou_bitmap_patch_tests.cpp)
target_link_libraries(ziliu_ui_sogou_bitmap_patch_tests PRIVATE ziliu_core d2d1 gdi32)
ziliu_configure_target(ziliu_ui_sogou_bitmap_patch_tests)

add_test(
  NAME ziliu_ui_sogou_bitmap_patch_tests
  COMMAND ziliu_ui_sogou_bitmap_patch_tests)

add_executable(ziliu_theme_manifest_tests theme_manifest_tests.cpp)
target_link_libraries(ziliu_theme_manifest_tests PRIVATE ziliu_core)
ziliu_configure_target(ziliu_theme_manifest_tests)

add_test(NAME ziliu_theme_manifest_tests COMMAND ziliu_theme_manifest_tests)

add_executable(ziliu_theme_sign_tests theme_sign_tests.cpp)
target_link_libraries(ziliu_theme_sign_tests PRIVATE ziliu_core)
ziliu_configure_target(ziliu_theme_sign_tests)
add_test(NAME ziliu_theme_sign_tests COMMAND ziliu_theme_sign_tests)

add_executable(ziliu_sogou_theme_tests sogou_theme_tests.cpp)
target_link_libraries(ziliu_sogou_theme_tests PRIVATE ziliu_core)
ziliu_configure_target(ziliu_sogou_theme_tests)

add_test(NAME ziliu_sogou_theme_tests COMMAND ziliu_sogou_theme_tests)

if(WIN32)
  add_executable(ziliu_sogou_ssf_import_tests sogou_ssf_import_tests.cpp
    ../src/settings/sogou_theme_import.cpp ../src/settings/sogou_ssf_container.cpp)
  target_link_libraries(ziliu_sogou_ssf_import_tests PRIVATE ziliu_core bcrypt ole32 windowscodecs)
  ziliu_configure_target(ziliu_sogou_ssf_import_tests)
  add_test(NAME ziliu_sogou_ssf_import_tests COMMAND ziliu_sogou_ssf_import_tests)
  set_tests_properties(ziliu_sogou_ssf_import_tests PROPERTIES TIMEOUT 30)
  add_executable(ziliu_sogou_ssf_container_tests
    sogou_ssf_container_tests.cpp
    ../src/settings/sogou_ssf_container.cpp)
  target_link_libraries(ziliu_sogou_ssf_container_tests PRIVATE bcrypt)
  ziliu_configure_target(ziliu_sogou_ssf_container_tests)

  add_test(
    NAME ziliu_sogou_ssf_container_tests
    COMMAND ziliu_sogou_ssf_container_tests)
endif()

add_executable(ziliu_ipc_tests ipc_tests.cpp)
target_link_libraries(ziliu_ipc_tests PRIVATE ziliu_ipc_client ziliu_ipc_server)
ziliu_configure_target(ziliu_ipc_tests)

add_test(NAME ziliu_ipc_tests COMMAND ziliu_ipc_tests)
set_tests_properties(ziliu_ipc_tests PROPERTIES TIMEOUT 10)

add_executable(ziliu_rime_engine_tests rime_engine_tests.cpp)
target_link_libraries(ziliu_rime_engine_tests PRIVATE ziliu_broker_engine)
add_dependencies(ziliu_rime_engine_tests ZiliuBroker)
ziliu_configure_target(ziliu_rime_engine_tests)

add_test(NAME ziliu_rime_engine_tests COMMAND ziliu_rime_engine_tests)
set_tests_properties(ziliu_rime_engine_tests PROPERTIES
  ENVIRONMENT "ZILIU_RIME_USER_DATA_DIR=${CMAKE_BINARY_DIR}/test-state/rime-v3"
  SKIP_RETURN_CODE 77
  TIMEOUT 120)

# The optional schemes skip until scripts/fetch-rime-schemes.ps1 has run.
add_executable(ziliu_rime_scheme_tests rime_scheme_tests.cpp)
target_link_libraries(ziliu_rime_scheme_tests PRIVATE ziliu_broker_engine)
add_dependencies(ziliu_rime_scheme_tests ZiliuBroker)
ziliu_configure_target(ziliu_rime_scheme_tests)
foreach(scheme IN ITEMS ice frost wanxiang)
  add_test(NAME ziliu_rime_scheme_${scheme}
           COMMAND ziliu_rime_scheme_tests ${scheme} "${CMAKE_BINARY_DIR}/test-state/rime-schemes")
  set_tests_properties(ziliu_rime_scheme_${scheme} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
endforeach()

add_executable(ziliu_usage_log_tests usage_log_tests.cpp)
target_link_libraries(ziliu_usage_log_tests PRIVATE ziliu_core)
ziliu_configure_target(ziliu_usage_log_tests)
add_test(NAME ziliu_usage_log_tests COMMAND ziliu_usage_log_tests)

add_executable(ziliu_usage_store_tests usage_store_tests.cpp)
target_link_libraries(ziliu_usage_store_tests PRIVATE ziliu_usage_store advapi32)
ziliu_configure_target(ziliu_usage_store_tests)
add_test(NAME ziliu_usage_store_tests
         COMMAND ziliu_usage_store_tests "${CMAKE_BINARY_DIR}/test-state/usage-store")
set_tests_properties(ziliu_usage_store_tests PROPERTIES TIMEOUT 30)

# The evaluation set must stay loadable; the stub run checks the tool itself,
# not ranking quality (see scripts/run-eval.ps1 for engine baselines).
add_test(NAME ziliu_eval_case_file
         COMMAND ZiliuEval --engine stub --cases "${PROJECT_SOURCE_DIR}/data/eval/ziliu-eval-v1.tsv"
                 --state "${CMAKE_BINARY_DIR}/test-state/eval")
set_tests_properties(ziliu_eval_case_file PROPERTIES TIMEOUT 30)

add_executable(ziliu_monthly_update_tests monthly_update_tests.cpp)
target_link_libraries(ziliu_monthly_update_tests PRIVATE ziliu_core)
ziliu_configure_target(ziliu_monthly_update_tests)
add_test(NAME ziliu_monthly_update_tests COMMAND ziliu_monthly_update_tests)
set_tests_properties(ziliu_monthly_update_tests PROPERTIES TIMEOUT 60)
