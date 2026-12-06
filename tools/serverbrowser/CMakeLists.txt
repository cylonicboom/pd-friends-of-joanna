# tools/serverbrowser - fojo-servers, the server browser outside the game.
# It builds without the game and without a ROM, two ways:
#
#   with pd: the top-level CMakeLists adds this folder, so `pdt build-port`
#   makes build/fojo-servers beside the game (FOJO_SERVERBROWSER=OFF to skip).
#
#   on its own:
#   cmake -S tools/serverbrowser -B build/serverbrowser
#   cmake --build build/serverbrowser
#   build/serverbrowser/fojo-servers --file servers.json
cmake_minimum_required(VERSION 3.16)
project(fojo-servers C CXX)

# added from the game's CMakeLists: leave the game's directory-wide flags
# behind (-include versioninfo.h, -Og, its defines and include paths). none of
# them are this program's, and the game's own net sources are built here the
# way their tests build them. CMAKE_<LANG>_FLAGS (an -m32 build, say) stay.
if(NOT CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
	set(FOJO_SERVERS_WITH_PD TRUE)
	set_property(DIRECTORY PROPERTY COMPILE_OPTIONS "")
	set_property(DIRECTORY PROPERTY COMPILE_DEFINITIONS "")
	set_property(DIRECTORY PROPERTY INCLUDE_DIRECTORIES "")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 11)

get_filename_component(FOJO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
set(IMGUI "${FOJO_ROOT}/port/third_party/imgui")
set(NETSRC "${FOJO_ROOT}/port/src/net")

find_package(Threads REQUIRED)
if(NOT FOJO_SERVERS_WITH_PD)
	find_package(SDL2 REQUIRED)
	find_package(OpenGL REQUIRED)
endif()

add_executable(fojo-servers
	main.cpp
	${IMGUI}/imgui.cpp
	${IMGUI}/imgui_draw.cpp
	${IMGUI}/imgui_tables.cpp
	${IMGUI}/imgui_widgets.cpp
	${IMGUI}/backends/imgui_impl_sdl2.cpp
	${IMGUI}/backends/imgui_impl_opengl3.cpp
	# the game's own list reader and reply codec, built the way their tests
	# build them: no pd, no ROM
	${NETSRC}/netbrowseinfo.c
	${NETSRC}/netservers.c
)
# the game's protocol version, so a server running another can be told apart
file(STRINGS "${FOJO_ROOT}/port/include/net/net.h" FOJO_PROTO_LINE REGEX "^#define NET_PROTOCOL_VER [0-9]+")
string(REGEX MATCH "[0-9]+" FOJO_PROTO "${FOJO_PROTO_LINE}")
if(FOJO_PROTO)
	target_compile_definitions(fojo-servers PRIVATE FOJO_PROTO=${FOJO_PROTO})
endif()
set_source_files_properties(${NETSRC}/netbrowseinfo.c PROPERTIES COMPILE_DEFINITIONS NETBROWSE_TEST)
set_source_files_properties(${NETSRC}/netservers.c PROPERTIES COMPILE_DEFINITIONS NETSERVERS_TEST)

target_include_directories(fojo-servers PRIVATE ${IMGUI} ${IMGUI}/backends ${FOJO_ROOT}/port/include)
if(FOJO_SERVERS_WITH_PD)
	# the same SDL2 and GL the game links: found once, by its CMakeLists
	target_include_directories(fojo-servers SYSTEM PRIVATE ${SDL2_INCLUDE_DIR})
	target_link_libraries(fojo-servers PRIVATE ${SDL2_LIBRARY} ${GL_LIBRARY})
elseif(TARGET SDL2::SDL2)
	target_link_libraries(fojo-servers PRIVATE SDL2::SDL2 OpenGL::GL)
else()
	target_include_directories(fojo-servers PRIVATE ${SDL2_INCLUDE_DIRS})
	target_link_libraries(fojo-servers PRIVATE ${SDL2_LIBRARIES} OpenGL::GL)
endif()
target_link_libraries(fojo-servers PRIVATE Threads::Threads)
if(APPLE)
	target_compile_definitions(fojo-servers PRIVATE GL_SILENCE_DEPRECATION)
endif()

if(FOJO_SERVERS_WITH_PD)
	# beside pd<region>.<arch>, not in build/tools/serverbrowser
	set_target_properties(fojo-servers PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
endif()
