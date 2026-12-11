add_executable(ZiliuUsageStats usage_stats_main.cpp)
target_link_libraries(ZiliuUsageStats PRIVATE ziliu_usage_store)
ziliu_configure_target(ZiliuUsageStats)
ziliu_add_version_resource(
  ZiliuUsageStats "Ziliu usage statistics exporter" "ZiliuUsageStats.exe" VFT_APP)
