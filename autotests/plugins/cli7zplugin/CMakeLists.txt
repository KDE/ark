set(RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})

include_directories(${CMAKE_SOURCE_DIR}/plugins/cli7zplugin/)

file(COPY ${CMAKE_BINARY_DIR}/plugins/cli7zplugin/kerfuffle_cli7z.json
     DESTINATION ${CMAKE_CURRENT_BINARY_DIR})

ecm_add_test(
    cli7ztest.cpp
    ${CMAKE_SOURCE_DIR}/plugins/cli7zplugin/cliplugin.cpp
    ${CMAKE_BINARY_DIR}/plugins/cli7zplugin/ark_debug.cpp
    LINK_LIBRARIES testhelper kerfuffle Qt::Test
    TEST_NAME cli7ztest
)

add_executable(fake7z fake7z.cpp)
set_target_properties(fake7z PROPERTIES
    OUTPUT_NAME 7z
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/fake7z"
    WIN32_EXECUTABLE FALSE
    MACOSX_BUNDLE FALSE
)
add_dependencies(cli7ztest fake7z)
target_compile_definitions(cli7ztest PRIVATE FAKE_7Z_DIR="$<TARGET_FILE_DIR:fake7z>")
