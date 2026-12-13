add_executable(smoke main.c stubs.c)
target_link_libraries(smoke PRIVATE psycross)
if(EMSCRIPTEN)
  set_target_properties(smoke PROPERTIES
    OUTPUT_NAME index SUFFIX ".html"
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/smoke)
  target_link_options(smoke PRIVATE --shell-file ${CMAKE_SOURCE_DIR}/web/shell.html)
endif()
