set(sandbox_default OFF)
# Embedded GUI test projects build the launcher with isolated dependencies.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR AND
   CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT CMAKE_CROSSCOMPILING)
    set(sandbox_default ON)
endif()
option(ZML_SANDBOX "Build the Modrinth OS sandbox backend" ${sandbox_default})
if(NOT ZML_SANDBOX)
    return()
endif()
find_package(Python3 REQUIRED COMPONENTS Interpreter)
find_package(Java 17 REQUIRED COMPONENTS Development)
find_program(CARGO_EXECUTABLE cargo REQUIRED)
set(sb "${CMAKE_CURRENT_SOURCE_DIR}/sandbox")
set(agent "${CMAKE_CURRENT_BINARY_DIR}/SandboxAgent.jar")
set(rust_dir "${CMAKE_CURRENT_BINARY_DIR}/sbox-target")
set(bridge "${rust_dir}/debug/${CMAKE_STATIC_LIBRARY_PREFIX}zml_sandbox${CMAKE_STATIC_LIBRARY_SUFFIX}")
file(GLOB_RECURSE agent_sources CONFIGURE_DEPENDS "${sb}/*.java" "${sb}/*.csv")
file(GLOB_RECURSE rust_sources CONFIGURE_DEPENDS "${sb}/*.rs" "${sb}/Cargo*" "${sb}/modrinth-sandbox/Cargo.toml")
add_custom_command(OUTPUT "${agent}"
    COMMAND Python3::Interpreter "${sb}/agent.py" "${agent}" "${Java_JAVAC_EXECUTABLE}"
    DEPENDS ${agent_sources} "${sb}/agent.py" VERBATIM)
add_custom_command(OUTPUT "${bridge}"
    COMMAND "${CMAKE_COMMAND}" -E env "ZML_AGENT_JAR=${agent}" CARGO_PROFILE_DEV_DEBUG=0
        "${CARGO_EXECUTABLE}" build --locked -j1 --manifest-path "${sb}/Cargo.toml" --target-dir "${rust_dir}"
    DEPENDS ${rust_sources} "${agent}" VERBATIM)
add_custom_target(zml_sandbox DEPENDS "${bridge}")
add_dependencies(zml zml_sandbox)
target_compile_definitions(zml PRIVATE ZML_SANDBOX)
target_link_libraries(zml PRIVATE "${bridge}")
if(WIN32)
    target_link_libraries(zml PRIVATE userenv bcrypt ntdll ws2_32 crypt32 secur32 advapi32 shell32 ole32)
else()
    find_package(OpenSSL REQUIRED)
    find_library(SECCOMP seccomp REQUIRED)
    target_link_libraries(zml PRIVATE OpenSSL::SSL OpenSSL::Crypto "${SECCOMP}")
endif()
install(FILES "${agent}" DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(FILES "${sb}/modrinth-sandbox/LICENSE-MIT" "${sb}/modrinth-sandbox/LICENSE-APACHE"
    "${sb}/ASM-LICENSE" "${sb}/Gson-LICENSE"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/zml/modrinth-sandbox")
