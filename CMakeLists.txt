cmake_minimum_required(VERSION 3.22)

project(obs-ffmpeg-qsv VERSION 1.0.1 LANGUAGES C)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)

option(BUILD_TESTS "Build unit and integration tests" ON)

find_package(libobs REQUIRED)

find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
	pkg_check_modules(FFMPEG IMPORTED_TARGET libavcodec libavutil)
endif()

if(NOT FFMPEG_FOUND)
	find_path(AVCODEC_INCLUDE_DIR libavcodec/avcodec.h REQUIRED)
	find_library(AVCODEC_LIBRARY avcodec REQUIRED)
	find_path(AVUTIL_INCLUDE_DIR libavutil/avutil.h REQUIRED)
	find_library(AVUTIL_LIBRARY avutil REQUIRED)

	add_library(PkgConfig::FFMPEG INTERFACE IMPORTED)
	set_target_properties(PkgConfig::FFMPEG PROPERTIES
		INTERFACE_INCLUDE_DIRECTORIES "${AVCODEC_INCLUDE_DIR};${AVUTIL_INCLUDE_DIR}"
		INTERFACE_LINK_LIBRARIES "${AVCODEC_LIBRARY};${AVUTIL_LIBRARY}"
	)
endif()

set(PLUGIN_CORE_SOURCES
	src/obs-ffmpeg-opts.c
	src/obs-ffmpeg-opts.h
	src/obs-ffmpeg-formats.h
	src/obs-ffmpeg-qsv.c
	src/obs-ffmpeg-qsv.h
)

add_library(obs-ffmpeg-qsv MODULE
	src/obs-ffmpeg-qsv-plugin.c
	${PLUGIN_CORE_SOURCES}
)

set_target_properties(obs-ffmpeg-qsv PROPERTIES
	PREFIX ""
	C_VISIBILITY_PRESET hidden
)

target_include_directories(obs-ffmpeg-qsv PRIVATE
	"${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_link_libraries(obs-ffmpeg-qsv PRIVATE
	OBS::libobs
	PkgConfig::FFMPEG
)

if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
	target_compile_options(obs-ffmpeg-qsv PRIVATE
		-Wall
		-Wextra
		-Wpedantic
		-Wno-unused-function
	)
endif()

include(GNUInstallDirs)

if(UNIX AND NOT APPLE)
	install(TARGETS obs-ffmpeg-qsv
		LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}/obs-plugins"
	)
	install(DIRECTORY data/
		DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/obs/obs-plugins/obs-ffmpeg-qsv"
	)
elseif(WIN32)
	install(TARGETS obs-ffmpeg-qsv
		RUNTIME DESTINATION "obs-plugins/64bit"
		LIBRARY DESTINATION "obs-plugins/64bit"
	)
	install(DIRECTORY data/
		DESTINATION "data/obs-plugins/obs-ffmpeg-qsv"
	)
endif()

if(BUILD_TESTS)
	enable_testing()
	add_executable(test_qsv
		tests/test_qsv.c
		${PLUGIN_CORE_SOURCES}
	)
	target_include_directories(test_qsv PRIVATE
		"${CMAKE_CURRENT_SOURCE_DIR}/src"
	)
	target_link_libraries(test_qsv PRIVATE
		OBS::libobs
		PkgConfig::FFMPEG
	)
	target_compile_definitions(test_qsv PRIVATE
		QSV_TEST_PLUGIN_PATH="$<TARGET_FILE:obs-ffmpeg-qsv>"
		QSV_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data"
	)
	if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
		target_compile_options(test_qsv PRIVATE
			-Wall
			-Wextra
			-Wpedantic
			-Wno-unused-function
		)
	endif()
	add_dependencies(test_qsv obs-ffmpeg-qsv)
	add_test(NAME qsv_tests COMMAND test_qsv)
endif()
