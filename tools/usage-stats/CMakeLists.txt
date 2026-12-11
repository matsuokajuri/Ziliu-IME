add_library(ziliu_usage_export STATIC usage_export.cpp)
target_include_directories(ziliu_usage_export PUBLIC .)
target_link_libraries(ziliu_usage_export PUBLIC ziliu_usage_store)
ziliu_configure_target(ziliu_usage_export)

add_executable(ZiliuUsageStats usage_stats_main.cpp)
target_link_libraries(ZiliuUsageStats PRIVATE ziliu_usage_export)
ziliu_configure_target(ZiliuUsageStats)
ziliu_add_version_resource(
  ZiliuUsageStats "Ziliu usage statistics exporter" "ZiliuUsageStats.exe" VFT_APP)
