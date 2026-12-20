add_library(ziliu_broker_engine STATIC src/rime_engine.cpp)

# Raw usage log storage (DPAPI, owner-only directory). Shared by the Broker,
# the stats tool and tests; never linked into the TIP.
add_library(ziliu_usage_store STATIC src/usage_store.cpp)
target_include_directories(ziliu_usage_store PUBLIC include)
target_link_libraries(ziliu_usage_store PUBLIC ziliu_core PRIVATE advapi32 bcrypt crypt32)
ziliu_configure_target(ziliu_usage_store)

set(ZILIU_DEPENDENCY_ROOT "${PROJECT_SOURCE_DIR}" CACHE PATH
    "Existing local checkout containing pinned librime, Rime Ice and runtime cache")
if(NOT EXISTS "${ZILIU_DEPENDENCY_ROOT}/third_party/librime/src/rime_api.h")
  message(FATAL_ERROR "The local librime headers are missing; set ZILIU_DEPENDENCY_ROOT to an existing prepared checkout.")
endif()
target_include_directories(ziliu_broker_engine PUBLIC include)
target_include_directories(ziliu_broker_engine SYSTEM PRIVATE
  "${ZILIU_DEPENDENCY_ROOT}/third_party/librime/src")
target_compile_definitions(
  ziliu_broker_engine PRIVATE ZILIU_DISTRIBUTION_VERSION="${ZILIU_RELEASE_VERSION}")
target_link_libraries(ziliu_broker_engine PUBLIC ziliu_core PRIVATE ole32 shell32)
ziliu_configure_target(ziliu_broker_engine)

add_executable(ZiliuBroker WIN32 src/broker_main.cpp)
target_link_libraries(ZiliuBroker PRIVATE ziliu_broker_engine ziliu_ipc_server ziliu_usage_store)
ziliu_configure_target(ZiliuBroker)
ziliu_add_version_resource(
  ZiliuBroker "Ziliu input method broker" "ZiliuBroker.exe" VFT_APP)

add_custom_target(ziliu_stage_rime_data ALL
  COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:ZiliuBroker>/data/rime"
  COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
          "${ZILIU_DEPENDENCY_ROOT}/third_party/rime-ice"
          "$<TARGET_FILE_DIR:ZiliuBroker>/data/rime"
  COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
          "${PROJECT_SOURCE_DIR}/data/ziliu"
          "$<TARGET_FILE_DIR:ZiliuBroker>/data/rime"
  COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
          "${PROJECT_SOURCE_DIR}/data/symbols"
          "$<TARGET_FILE_DIR:ZiliuBroker>/data/rime"
  COMMENT "Staging pinned Rime Ice data and Ziliu overlays")
add_dependencies(ZiliuBroker ziliu_stage_rime_data)

# Optional schemes (scripts/fetch-rime-schemes.ps1), each in a folder of its own.
foreach(scheme IN ITEMS frost wanxiang)
  set(scheme_source "${ZILIU_DEPENDENCY_ROOT}/.cache/rime-schemes/${scheme}")
  if(EXISTS "${scheme_source}/default.yaml")
    set(scheme_target "$<TARGET_FILE_DIR:ZiliuBroker>/data/rime-${scheme}")
    set(scheme_model)
    if(scheme STREQUAL "wanxiang")
      set(scheme_model COMMAND ${CMAKE_COMMAND} -E copy_if_different
          "${ZILIU_DEPENDENCY_ROOT}/.cache/rime-schemes/dl/wanxiang-lts-zh-hans.gram"
          "${scheme_target}")
    endif()
    add_custom_target(ziliu_stage_rime_${scheme} ALL
      COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
              "${scheme_source}" "${scheme_target}"
      COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
              "${PROJECT_SOURCE_DIR}/data/schemes/rime-${scheme}" "${scheme_target}"
      COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
              "${PROJECT_SOURCE_DIR}/data/symbols" "${scheme_target}"
      ${scheme_model}
      COMMENT "Staging the Rime ${scheme} scheme"
      VERBATIM)
    add_dependencies(ZiliuBroker ziliu_stage_rime_${scheme})
  endif()
endforeach()

set(ZILIU_RIME_RUNTIME_DLL
    "${ZILIU_DEPENDENCY_ROOT}/.cache/librime-runtime/dist/lib/rime.dll")
if(EXISTS "${ZILIU_RIME_RUNTIME_DLL}")
  add_custom_target(ziliu_stage_rime_runtime ALL
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${ZILIU_RIME_RUNTIME_DLL}"
            "$<TARGET_FILE_DIR:ZiliuBroker>/rime.dll"
    COMMENT "Staging verified librime 1.17.0 runtime")
  add_dependencies(ZiliuBroker ziliu_stage_rime_runtime)
else()
  message(STATUS
    "Verified librime runtime not found; run scripts/fetch-librime-runtime.ps1. "
    "Broker will use the deterministic fallback engine.")
endif()
