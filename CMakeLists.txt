cmake_minimum_required(VERSION 3.16)

execute_process(
  COMMAND git describe --tags --always --dirty
  WORKING_DIRECTORY "${CMAKE_CURRENT_LIST_DIR}"
  RESULT_VARIABLE GIT_VERSION_RESULT
  OUTPUT_VARIABLE GIT_PROJECT_VERSION
  OUTPUT_STRIP_TRAILING_WHITESPACE
  ERROR_QUIET
)
if("${GIT_VERSION_RESULT}" STREQUAL "0" AND NOT GIT_PROJECT_VERSION STREQUAL "")
  set(PROJECT_VER "${GIT_PROJECT_VERSION}")
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(nanovna_dipstick_companion)
