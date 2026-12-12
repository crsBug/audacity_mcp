#
# Audacity: A Digital Audio Editor
#
# Small console program that MCP clients start. It connects their
# standard input/output to the running application.

qt_add_executable(audacity-mcp main.cpp ../resources/mcp.qrc)
set_target_properties(audacity-mcp PROPERTIES AUTORCC ON WIN32_EXECUTABLE OFF MACOSX_BUNDLE OFF)
target_include_directories(audacity-mcp PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(audacity-mcp PRIVATE Qt::Core Qt::Network)
install(TARGETS audacity-mcp RUNTIME DESTINATION bin)
