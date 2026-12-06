# tools/serverbrowser - fojo-servers, the server browser outside the game.
# Its own small project: it builds without the game and without a ROM.
#
#   cmake -S tools/serverbrowser -B build/serverbrowser
#   cmake --build build/serverbrowser
#   build/serverbrowser/fojo-servers --file servers.json
cmake_minimum_required(VERSION 3.16)
project(fojo-servers C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 11)

get_filename_component(FOJO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
set(IMGUI "${FOJO_ROOT}/port/third_party/imgui")
set(NETSRC "${FOJO_ROOT}/port/src/net")

find_package(SDL2 REQUIRED)
find_package(OpenGL REQUIRED)
find_package(Threads REQUIRED)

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
set_source_files_properties(${NETSRC}/netbrowseinfo.c PROPERTIES COMPILE_DEFINITIONS NETBROWSE_TEST)
set_source_files_properties(${NETSRC}/netservers.c PROPERTIES COMPILE_DEFINITIONS NETSERVERS_TEST)

target_include_directories(fojo-servers PRIVATE ${IMGUI} ${IMGUI}/backends ${FOJO_ROOT}/port/include)
if(TARGET SDL2::SDL2)
	target_link_libraries(fojo-servers PRIVATE SDL2::SDL2)
else()
	target_include_directories(fojo-servers PRIVATE ${SDL2_INCLUDE_DIRS})
	target_link_libraries(fojo-servers PRIVATE ${SDL2_LIBRARIES})
endif()
target_link_libraries(fojo-servers PRIVATE OpenGL::GL Threads::Threads)
if(APPLE)
	target_compile_definitions(fojo-servers PRIVATE GL_SILENCE_DEPRECATION)
endif()
