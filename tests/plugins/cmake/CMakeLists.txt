cmake_minimum_required(VERSION 3.24)
project(shop VERSION 1.2.0 LANGUAGES CXX)

include(GNUInstallDirs)
include(cmake/Warnings.cmake)

set(CMAKE_CXX_STANDARD 20)
set(SHOP_SOURCES src/order.cpp src/customer.cpp)
option(SHOP_BUILD_TESTS "Build the tests" ON)

function(shop_add_test name)
  add_executable(${name} ${ARGN})
  target_link_libraries(${name} PRIVATE shop_core)
  add_test(NAME ${name} COMMAND ${name})
endfunction()

macro(shop_warn target)
  target_compile_options(${target} PRIVATE -Wall -Wextra)
endmacro()

add_library(shop_core STATIC ${SHOP_SOURCES})
target_include_directories(shop_core PUBLIC include)
shop_warn(shop_core)

add_executable(shop_cli src/main.cpp)
target_link_libraries(shop_cli PRIVATE shop_core)

add_subdirectory(third_party/fmt)

if(SHOP_BUILD_TESTS)
  enable_testing()
  shop_add_test(order_test tests/order_test.cpp)
endif()

foreach(lang IN ITEMS en de)
  message(STATUS "locale: $ENV{SHOP_LOCALE_DIR}/${lang}")
endforeach()
