cmake_minimum_required(VERSION 3.16)

project(offsetAllocator LANGUAGES CXX)

if(DEFINED PROJECT_IS_TOP_LEVEL)
    set(OA_IS_TOP_LEVEL ${PROJECT_IS_TOP_LEVEL})
elseif(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    set(OA_IS_TOP_LEVEL ON)
else()
    set(OA_IS_TOP_LEVEL OFF)
endif()

option(OFFSET_ALLOCATOR_BUILD_TESTS "Build OffsetAllocator unit tests" ${OA_IS_TOP_LEVEL})
option(OFFSET_ALLOCATOR_BUILD_BENCHMARKS "Build OffsetAllocator benchmarks" ${OA_IS_TOP_LEVEL})

set(SOURCE_FILES
    offsetAllocator.cpp
    offsetAllocator.hpp
)

add_library(${PROJECT_NAME} ${SOURCE_FILES})
target_include_directories(${PROJECT_NAME} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_features(${PROJECT_NAME} PUBLIC cxx_std_20)
target_compile_definitions(${PROJECT_NAME} PRIVATE $<$<CONFIG:Debug>:DEBUG>)

if(COMMAND setup_target_libs)
    setup_target_libs(${PROJECT_NAME})
endif()

if(OFFSET_ALLOCATOR_BUILD_TESTS)
    include(CTest)

    add_executable(offsetAllocatorTests offsetAllocatorTests.cpp)
    target_link_libraries(offsetAllocatorTests PRIVATE ${PROJECT_NAME})
    target_compile_definitions(offsetAllocatorTests PRIVATE $<$<CONFIG:Debug>:DEBUG>)
    add_test(NAME offsetAllocatorTests COMMAND offsetAllocatorTests)

    add_executable(offsetAllocatorTests16
        offsetAllocator.cpp
        offsetAllocatorTests.cpp
    )
    target_include_directories(offsetAllocatorTests16 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_features(offsetAllocatorTests16 PRIVATE cxx_std_20)
    target_compile_definitions(offsetAllocatorTests16 PRIVATE
        USE_16_BIT_NODE_INDICES
        $<$<CONFIG:Debug>:DEBUG>
    )
    add_test(NAME offsetAllocatorTests16 COMMAND offsetAllocatorTests16)
endif()

if(OFFSET_ALLOCATOR_BUILD_BENCHMARKS)
    add_executable(offsetAllocatorBench benchmarks/allocatorBench.cpp)
    target_link_libraries(offsetAllocatorBench PRIVATE ${PROJECT_NAME})
    set_target_properties(offsetAllocatorBench PROPERTIES
        INTERPROCEDURAL_OPTIMIZATION OFF
    )

    add_executable(offsetAllocatorMemory benchmarks/allocatorMemory.cpp)
    target_link_libraries(offsetAllocatorMemory PRIVATE ${PROJECT_NAME})
    set_target_properties(offsetAllocatorMemory PROPERTIES
        INTERPROCEDURAL_OPTIMIZATION OFF
    )

    add_executable(offsetAllocatorBench16
        offsetAllocator.cpp
        benchmarks/allocatorBench.cpp
    )
    target_include_directories(offsetAllocatorBench16 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_features(offsetAllocatorBench16 PRIVATE cxx_std_20)
    target_compile_definitions(offsetAllocatorBench16 PRIVATE USE_16_BIT_NODE_INDICES)
    set_target_properties(offsetAllocatorBench16 PROPERTIES
        INTERPROCEDURAL_OPTIMIZATION OFF
    )

    add_executable(offsetAllocatorMemory16
        offsetAllocator.cpp
        benchmarks/allocatorMemory.cpp
    )
    target_include_directories(offsetAllocatorMemory16 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_features(offsetAllocatorMemory16 PRIVATE cxx_std_20)
    target_compile_definitions(offsetAllocatorMemory16 PRIVATE USE_16_BIT_NODE_INDICES)
    set_target_properties(offsetAllocatorMemory16 PROPERTIES
        INTERPROCEDURAL_OPTIMIZATION OFF
    )
endif()
