cmake_minimum_required(VERSION 3.20)
project(CompoundScale VERSION 1.7.0 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
option(CS_POSTGRES "Enable PostgreSQL via libpq" OFF)
find_package(Threads REQUIRED)
if(MSVC)
  add_compile_options(/utf-8 /bigobj /permissive- /W3)
  add_compile_definitions(_CRT_SECURE_NO_WARNINGS NOMINMAX _WIN32_WINNT=0x0A00)
else()
  add_compile_options(-Wall -Wextra -Wpedantic)
endif()
add_library(core backend/platform.cpp backend/app/calendar.cpp backend/notes/service.cpp
  backend/market/batch.cpp backend/market/market.cpp backend/market/coverage.cpp
  backend/market/quotes.cpp backend/market/records.cpp
  backend/market/saved.cpp backend/market/disclosures.cpp
  backend/market/source_input.cpp backend/market/source_trial.cpp
  backend/valuation/financials.cpp backend/valuation/forecast.cpp backend/valuation/liquidity.cpp
  backend/valuation/models.cpp backend/valuation/plans.cpp backend/valuation/percentiles.cpp
  backend/research/industry.cpp backend/research/hydro.cpp backend/research/aluminum.cpp
  backend/research/fiscal.cpp backend/research/fiscal_context.cpp backend/research/fiscal_review.cpp
  backend/research/fiscal_ai.cpp backend/valuation/fiscal_math.cpp
  backend/research/evidence.cpp backend/research/lenses.cpp backend/research/review.cpp
  backend/research/integrations.cpp backend/research/statistics.cpp
  backend/portfolio/ledger.cpp backend/portfolio/watch.cpp backend/portfolio/impact.cpp
  backend/portfolio/tracking.cpp backend/research/decisions.cpp
  backend/valuation/valuation.cpp backend/storage/store.cpp backend/research/service.cpp)
target_include_directories(core PUBLIC backend)
target_include_directories(core SYSTEM PUBLIC third_party)
target_link_libraries(core PUBLIC Threads::Threads)
if(WIN32)
  target_link_libraries(core PUBLIC bcrypt ws2_32)
else()
  find_package(OpenSSL REQUIRED)
  target_link_libraries(core PUBLIC OpenSSL::Crypto)
endif()
if(CS_POSTGRES)
  find_package(PostgreSQL REQUIRED)
  target_compile_definitions(core PUBLIC CS_POSTGRES)
  target_link_libraries(core PUBLIC PostgreSQL::PostgreSQL)
endif()
add_library(services backend/app/refresh.cpp backend/app/portfolio.cpp backend/app/history.cpp backend/http/api.cpp)
target_link_libraries(services PUBLIC core)
add_executable(compoundscale backend/app/main.cpp)
target_link_libraries(compoundscale PRIVATE services)
include(CTest)
if(BUILD_TESTING)
  add_executable(refresh_fixture backend/app/main.cpp)
  target_link_libraries(refresh_fixture PRIVATE services)
  target_compile_definitions(refresh_fixture PRIVATE CS_TEST_CLOCK)
  add_executable(market_tests tests/market.cpp)
  target_link_libraries(market_tests PRIVATE core)
  add_test(NAME market COMMAND market_tests)
  set_tests_properties(market PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
  foreach(test_name IN ITEMS platform financials forecast liquidity models percentiles hydro aluminum industry evidence lenses review ledger watch decisions impact integrations statistics calendar disclosures source_trial fiscal fiscal_ai fiscal_math fiscal_quality fiscal_review)
    add_executable(${test_name}_tests tests/${test_name}.cpp)
    target_link_libraries(${test_name}_tests PRIVATE core)
    add_test(NAME ${test_name} COMMAND ${test_name}_tests)
    set_tests_properties(${test_name} PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
  endforeach()
  set_tests_properties(integrations statistics fiscal fiscal_ai PROPERTIES ENVIRONMENT "CS_DEEPSEEK_KEY=;CS_TUSHARE_TOKEN=")
  add_executable(notes_tests tests/notes.cpp)
  target_link_libraries(notes_tests PRIVATE core)
  add_test(NAME notes COMMAND notes_tests)
  set_tests_properties(notes PROPERTIES ENVIRONMENT "CS_DATABASE_URL=")
  if(EXISTS "${CMAKE_SOURCE_DIR}/tests/research.cpp")
    add_executable(research_tests tests/research.cpp)
    target_link_libraries(research_tests PRIVATE core)
    add_test(NAME research COMMAND research_tests)
  endif()
endif()
