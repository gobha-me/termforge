# 75gengradient: exercise tools/gen_gradient.hpp through ImageLoader.

add_executable(75gengradient-test
  ${PROJECT_SOURCE_DIR}/test/main.cpp
  test.cpp
)

target_include_directories(75gengradient-test
  PUBLIC ${PROJECT_SOURCE_DIR}/include
  PUBLIC ${PROJECT_SOURCE_DIR}/src/lib
  PUBLIC ${PROJECT_SOURCE_DIR}/test/include
  PUBLIC ${PROJECT_SOURCE_DIR}/test
  PRIVATE ${PROJECT_SOURCE_DIR}/tools
)

target_link_libraries(75gengradient-test
  PRIVATE Catch2::Catch2
  PRIVATE ${PROJECT_NAME}::lib
)

if (${PROJECT_NAME}_TOOLS)
  add_test(NAME gen-gradient-cli
    COMMAND bash ${CMAKE_CURRENT_LIST_DIR}/assert_cli.sh $<TARGET_FILE:gen_gradient>
  )
endif ()
