include(CTest)

set(CMAKE_INCLUDE_CURRENT_DIR ON)
set(CMAKE_AUTOMOC ON)

set(LMMS_TESTS
	src/core/ArrayVectorTest.cpp
	src/core/AudioBufferTest.cpp
	src/core/AutomatableModelTest.cpp
	src/core/MathTest.cpp
	src/core/ProjectVersionTest.cpp
	src/core/RelativePathsTest.cpp
	src/core/TimelineTest.cpp
	src/tracks/AutomationTrackTest.cpp
)

if(LMMS_HAVE_AIDE)
	list(APPEND LMMS_TESTS src/aide/AideSessionTest.cpp src/aide/AideSurfaceTest.cpp src/aide/AideViewTest.cpp
		src/aide/AideWorkshopTest.cpp)
endif()

foreach(LMMS_TEST_SRC IN LISTS LMMS_TESTS)
	# TODO CMake 3.20: Use cmake_path
	get_filename_component(LMMS_TEST_NAME ${LMMS_TEST_SRC} NAME_WE)

	add_executable(${LMMS_TEST_NAME} ${LMMS_TEST_SRC})
	add_test(NAME ${LMMS_TEST_NAME} COMMAND ${LMMS_TEST_NAME})

	# TODO CMake 3.12: Propagate usage requirements by linking to lmmsobjs
	target_include_directories(${LMMS_TEST_NAME} PRIVATE $<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>)

	target_static_libraries("${LMMS_TEST_NAME}" PRIVATE lmmsobjs)
	target_link_libraries(${LMMS_TEST_NAME} PRIVATE
		${QT_LIBRARIES}
		${QT_QTTEST_LIBRARY}
	)

	target_compile_features(${LMMS_TEST_NAME} PRIVATE cxx_std_20)
	target_compile_definitions(${LMMS_TEST_NAME} PRIVATE LMMS_TESTING)
endforeach()

if(LMMS_HAVE_AIDE)
	# The surface's test hears an instrument play, so it needs that plugin built and found.
	add_dependencies(AideSurfaceTest tripleoscillator)
	target_compile_definitions(AideSurfaceTest PRIVATE AIDE_TEST_PLUGIN_DIR="${CMAKE_BINARY_DIR}/plugins")

	# The view's test starts LMMS's whole window, on no screen, with this tree's themes and samples.
	add_dependencies(AideViewTest tripleoscillator)
	target_compile_definitions(AideViewTest PRIVATE AIDE_TEST_PLUGIN_DIR="${CMAKE_BINARY_DIR}/plugins"
		AIDE_TEST_DATA_DIR="${CMAKE_SOURCE_DIR}/data/")

	# A session with a real cogent, driven from standard input. Not a test that
	# CTest runs: it needs a cogent to connect to. See doc/aide.md.
	add_executable(AideLiveSession src/aide/AideLiveSession.cpp)
	target_include_directories(AideLiveSession PRIVATE $<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>)
	target_static_libraries(AideLiveSession PRIVATE lmmsobjs)
	target_link_libraries(AideLiveSession PRIVATE ${QT_LIBRARIES})
	target_compile_features(AideLiveSession PRIVATE cxx_std_20)

	# The relay of sessions, to run by itself. See doc/aide-session.md.
	add_executable(LmmsSessionRelay src/aide/LmmsSessionRelay.cpp)
	target_include_directories(LmmsSessionRelay PRIVATE $<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>)
	target_static_libraries(LmmsSessionRelay PRIVATE lmmsobjs)
	target_link_libraries(LmmsSessionRelay PRIVATE ${QT_LIBRARIES})
	target_compile_features(LmmsSessionRelay PRIVATE cxx_std_20)
endif()
