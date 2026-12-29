cmake_minimum_required(VERSION 3.16)
set(COMPONENTS main)
set(PROJECT_VER "2.0.0-beta.19")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(aioc_igate)

# Resolve the APRS-IS pool again on every reconnect, even within the server TTL.
idf_component_get_property(lwip_lib lwip COMPONENT_LIB)
target_compile_definitions(${lwip_lib} PRIVATE DNS_MAX_TTL=0)
