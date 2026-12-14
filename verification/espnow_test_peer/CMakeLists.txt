cmake_minimum_required(VERSION 3.16)

# Build only main and required SDK dependencies; no LCD or unused drivers.
set(COMPONENTS main)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(honeycomb_espnow_test_peer)
