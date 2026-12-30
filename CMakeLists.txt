cmake_minimum_required(VERSION 3.10)
project(BackTester)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

#uses fast build unless told not to-> about 20x faster
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
	set(CMAKE_BUILD_TYPE Release CACHE STRING "build type (Release, Debug, RelWithDebInfo)" FORCE)
endif()

#makes it for this computer's cpu
#DON'T add -ffast-math -> changes the order sums are done in so answers change
#OFF-> works on other computers too but last digit might change
option(BACKTESTER_NATIVE "tune for the CPU the program is built on (-mcpu=native / -march=native)" ON)
include(CheckCXXCompilerFlag)
check_cxx_compiler_flag("-mcpu=native" HAS_MCPU_NATIVE)
check_cxx_compiler_flag("-march=native" HAS_MARCH_NATIVE)
if(NOT BACKTESTER_NATIVE)
	#nothing  to add
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "arm64|aarch64" AND HAS_MCPU_NATIVE)
	add_compile_options(-mcpu=native)
elseif(HAS_MARCH_NATIVE)
	add_compile_options(-march=native)
endif()

#extra options for finding bugs (all off normally)
#cmake -B build-dev -DBACKTESTER_WARNINGS=ON -> shows warnings
#cmake -B build-dev -DBACKTESTER_WARNINGS=ON -DBACKTESTER_WERROR=ON -> warnings stop the build
#cmake -B build-asan -DCMAKE_BUILD_TYPE=Debug -DBACKTESTER_SANITIZE=ON -> finds memory errors
option(BACKTESTER_WARNINGS "build with -Wall -Wextra -Wpedantic -Wshadow -Wconversion" OFF)
option(BACKTESTER_WERROR "treat warnings as errors" OFF)
option(BACKTESTER_SANITIZE "build with AddressSanitizer and UndefinedBehaviorSanitizer (use a Debug build)" OFF)
if(BACKTESTER_WARNINGS)
	add_compile_options(-Wall -Wextra -Wpedantic -Wshadow -Wconversion)
endif()
if(BACKTESTER_WERROR)
	add_compile_options(-Werror)
endif()
if(BACKTESTER_SANITIZE)
	add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
	string(APPEND CMAKE_EXE_LINKER_FLAGS " -fsanitize=address,undefined")  #older cmake doesnt have add_link_options
endif()

find_package(Threads REQUIRED)

#every file
add_executable(BackTester
	main.cpp
	DataLoader.cpp
	Cointegration.cpp
	Kalman.cpp
	Signals.cpp
	Trading.cpp
	Evaluation.cpp
	Filters.cpp
	Backtest.cpp
	Metrics.cpp
	WalkForward.cpp
	Holdout.cpp
	Market.cpp
	Engine.cpp
	Screen.cpp
	Verify.cpp
	Bench.cpp
	Research.cpp
)
target_link_libraries(BackTester PRIVATE Threads::Threads)

#to build: cmake -B build && cmake --build build -j
