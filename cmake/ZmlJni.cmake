include_guard(GLOBAL)
set(ZML_JNI_SOURCE_ROOT "${CMAKE_CURRENT_LIST_DIR}/..")

function(zml_enable_jni target)
    # 仅使用 JNI 头文件，运行时动态加载用户选择的 JVM，不链接构建机的 libjvm。
    find_package(Java 17 REQUIRED COMPONENTS Development)
    # javac 始终在构建机运行，JNI 头文件则必须符合目标平台 ABI。
    set(ZML_TARGET_JAVA_HOME "" CACHE PATH "Target JDK root (JNI headers only; required when cross-compiling)")
    if(ZML_TARGET_JAVA_HOME)
        set(jni_home "${ZML_TARGET_JAVA_HOME}")
    elseif(CMAKE_CROSSCOMPILING)
        message(FATAL_ERROR "Set ZML_TARGET_JAVA_HOME to a target JDK containing include/jni.h and include/win32/jni_md.h; keep JAVA_HOME pointing to the host JDK")
    else()
        file(REAL_PATH "${Java_JAVAC_EXECUTABLE}" javac_real)
        get_filename_component(java_bin "${javac_real}" DIRECTORY)
        get_filename_component(jni_home "${java_bin}" DIRECTORY)
    endif()
    if(WIN32)
        set(jni_platform win32)
    elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        set(jni_platform linux)
    else()
        message(FATAL_ERROR "Unsupported JNI target: ${CMAKE_SYSTEM_NAME}")
    endif()
    find_path(ZML_JNI_INCLUDE_DIR jni.h PATHS "${jni_home}/include"
        NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH REQUIRED)
    find_path(ZML_JNI_PLATFORM_INCLUDE_DIR jni_md.h PATHS "${jni_home}/include/${jni_platform}"
        NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH REQUIRED)
    set(generated "${CMAKE_CURRENT_BINARY_DIR}/${target}_jni")
    # 精简交叉 SDK 只有目标 JNI 头。单独复制平台无关的 JVMTI 表声明，
    # 保持其中的 jni.h 和调用约定来自目标平台。
    if(NOT EXISTS "${ZML_JNI_INCLUDE_DIR}/jvmti.h")
        file(REAL_PATH "${Java_JAVAC_EXECUTABLE}" host_javac)
        get_filename_component(host_bin "${host_javac}" DIRECTORY)
        configure_file("${host_bin}/../include/jvmti.h" "${generated}/jvmti.h" COPYONLY)
    endif()
    set(bridge "${generated}/org/zml/launcher/ZmlJniBootstrap.class")
    set(header "${generated}/ZmlJniBootstrapBytes.hpp")
    add_custom_command(OUTPUT "${header}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${generated}"
        COMMAND "${Java_JAVAC_EXECUTABLE}" --release 8 -Xlint:-options -encoding UTF-8 -d "${generated}"
            "${ZML_JNI_SOURCE_ROOT}/src/GameRunner/java/ZmlJniBootstrap.java"
        COMMAND "${CMAKE_COMMAND}" "-DINPUT=${bridge}" "-DOUTPUT=${header}"
            -P "${ZML_JNI_SOURCE_ROOT}/cmake/EmbedJniClass.cmake"
        DEPENDS "${ZML_JNI_SOURCE_ROOT}/src/GameRunner/java/ZmlJniBootstrap.java"
            "${ZML_JNI_SOURCE_ROOT}/cmake/EmbedJniClass.cmake"
        BYPRODUCTS "${bridge}"
        VERBATIM)
    target_sources(${target} PRIVATE "${header}" "${ZML_JNI_SOURCE_ROOT}/src/GameRunner/JvmtiSnapshot.cpp")
    target_include_directories(${target} PRIVATE "${generated}" "${ZML_JNI_INCLUDE_DIR}" "${ZML_JNI_PLATFORM_INCLUDE_DIR}")
endfunction()
