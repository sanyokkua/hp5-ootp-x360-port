project("XenonTests")

file(GLOB TEST_FILES *.cpp)

if(TEST_FILES)
    add_executable(XenonTests 
        ${TEST_FILES}
    )
    target_link_libraries(XenonTests 
        PUBLIC 
            XenonUtils
            fmt::fmt
    )
    target_compile_options(XenonTests
        PRIVATE 
            "-Wno-unused-label"
            "-Wno-unused-variable"
    )
    # x86 hosts get native SSE/AVX; everything else (arm64) goes through SIMDe.
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
        target_compile_options(XenonTests PRIVATE "-march=sandybridge")
    endif()
endif()
