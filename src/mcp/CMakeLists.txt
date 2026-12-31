find_package(Qt6 REQUIRED COMPONENTS Core Network)

add_executable(macape-mcp macape-mcp.cpp mcpsocket.h)
target_link_libraries(macape-mcp PRIVATE Qt6::Core Qt6::Network)

if(APPLE)
    # Beside the application executable, so it is carried in the bundle.
    add_custom_command(TARGET macape-mcp POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:macape-mcp> $<TARGET_BUNDLE_DIR:tuxape>/Contents/MacOS/macape-mcp
        COMMENT "Putting macape-mcp in MacAPE.app")
    add_dependencies(macape-mcp tuxape)
endif()
