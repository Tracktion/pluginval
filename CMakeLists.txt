cmake_minimum_required(VERSION 3.15)

file(STRINGS VERSION CURRENT_VERSION LIMIT_COUNT 1)
project(pluginval VERSION ${CURRENT_VERSION})

# Just compliing pluginval
if (pluginval_IS_TOP_LEVEL)
    if (APPLE)
        # Target OS versions down to 10.11
        set (CMAKE_OSX_DEPLOYMENT_TARGET "10.11" CACHE INTERNAL "")

        # Uncomment to produce a universal binary
        # set(CMAKE_OSX_ARCHITECTURES arm64 x86_64)
        set(PLUGINVAL_ENABLE_RTCHECK ON)
    elseif (CMAKE_SYSTEM_NAME STREQUAL "Linux")
        # Disable rtcheck on Linux for now until further testing on real Linux systems has been done
        # set(PLUGINVAL_ENABLE_RTCHECK ON)
    endif()
else()
    # compiling as a "dependency" of another JUCE CMake project
    if (NOT COMMAND juce_add_module)
        message(FATAL_ERROR "JUCE must be added to your project before pluginval!")
    endif ()
endif()

# sanitizer options, from https://github.com/sudara/cmake-includes/blob/main/Sanitizers.cmake
# set the corresponding option ON to turn on Address/Thread Sanitizer
option(WITH_ADDRESS_SANITIZER "Enable Address Sanitizer" OFF)
option(WITH_THREAD_SANITIZER "Enable Thread Sanitizer" OFF)

# Builds the in-repo dogfood plugins (e.g. the tone generator) used by the
# acceptance self-tests. Off for normal release builds.
option(PLUGINVAL_BUILD_TEST_PLUGINS "Build the in-repo test plugins used by the acceptance self-tests" OFF)

message(STATUS "Sanitizers: ASan=${WITH_ADDRESS_SANITIZER} TSan=${WITH_THREAD_SANITIZER}")
if (WITH_ADDRESS_SANITIZER)
    if (MSVC)
        add_compile_options(/fsanitize=address)
    elseif (CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        # also enable UndefinedBehaviorSanitizer
        # https://clang.llvm.org/docs/UndefinedBehaviorSanitizer.html
        add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
        link_libraries(-fsanitize=address)
    endif ()
    message("Address Sanitizer enabled")
endif ()

if (WITH_THREAD_SANITIZER)
    if (CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        add_compile_options(-fsanitize=thread -g -fno-omit-frame-pointer)
        link_libraries(-fsanitize=thread)
        message("Thread Sanitizer enabled")
    endif ()
endif ()

# Disable rtcheck if sanitizers is enabled
if (WITH_ADDRESS_SANITIZER OR WITH_THREAD_SANITIZER)
    set(PLUGINVAL_ENABLE_RTCHECK OFF CACHE BOOL "Disable rtcheck when using sanitizers" FORCE)
    message(STATUS "Disabling rtcheck because a sanitizer is enabled")
endif()

# Adds all the module sources so they appear correctly in the IDE
set_property(GLOBAL PROPERTY USE_FOLDERS YES)
option(JUCE_ENABLE_MODULE_SOURCE_GROUPS "Enable Module Source Groups" ON)

include(cmake/CPM.cmake)
CPMAddPackage("gh:Neargye/magic_enum#v0.9.7")
CPMAddPackage("gh:CLIUtils/CLI11@2.6.2")

# Can't use "gh:nlohmann/json@3.12.0" shorthand.
# The name of the installed CMake package is 'nlohmann_json',
# not 'json', so the shorthand breaks CPM_USE_LOCAL_PACKAGES
# because it tries to "find_package(json ...)", which fails.
CPMAddPackage(
    NAME nlohmann_json
    VERSION 3.12.0
    GITHUB_REPOSITORY nlohmann/json
)

# xxHash is used header-only (XXH_INLINE_ALL) for the acceptance-test config hash
CPMAddPackage(
    NAME xxHash
    GITHUB_REPOSITORY Cyan4973/xxHash
    VERSION 0.8.3
    DOWNLOAD_ONLY YES)

if(PLUGINVAL_ENABLE_RTCHECK)
    # Pinned to a commit with set_error_handler (Tracktion/rtcheck#2)
    CPMAddPackage("gh:Tracktion/rtcheck#1439c05af2f92a7e0dd218a337d132e39f4f155a")
endif()

# Only fetch JUCE when top-level (when used as dependency, JUCE is already available)
if (pluginval_IS_TOP_LEVEL)
    CPMAddPackage("gh:juce-framework/juce#9.0.4")
endif()


# VST3 Validator integration - embeds Steinberg's vstvalidator directly into pluginval
option(PLUGINVAL_VST3_VALIDATOR "Build with embedded VST3 validator" ON)

if(PLUGINVAL_VST3_VALIDATOR)
    # Use static CRT on Windows to match pluginval's settings
    set(SMTG_USE_STATIC_CRT ON CACHE BOOL "" FORCE)

    CPMAddPackage(
        NAME vst3sdk
        GITHUB_REPOSITORY steinbergmedia/vst3sdk
        GIT_TAG v3.7.14_build_55
        OPTIONS
            "SMTG_ENABLE_VST3_PLUGIN_EXAMPLES OFF"
            "SMTG_ENABLE_VST3_HOSTING_EXAMPLES OFF"
            "SMTG_ENABLE_VSTGUI_SUPPORT OFF"
            "SMTG_ADD_VSTGUI OFF"
            "SMTG_RUN_VST_VALIDATOR OFF"
            "SMTG_CREATE_BUNDLE_FOR_WINDOWS OFF"
    )
endif()

if (DEFINED ENV{VST2_SDK_DIR})
    MESSAGE(STATUS "Building with VST2 SDK: $ENV{VST2_SDK_DIR}")
    juce_set_vst2_sdk_path($ENV{VST2_SDK_DIR})
else()
    MESSAGE(STATUS "Not building with VST2")
endif()

juce_add_gui_app(pluginval
    BUNDLE_ID                       com.Tracktion.pluginval
    COMPANY_NAME                    Tracktion
    ICON_BIG                        "${CMAKE_CURRENT_SOURCE_DIR}/source/binarydata/icon.png"
    HARDENED_RUNTIME_ENABLED        TRUE
    HARDENED_RUNTIME_OPTIONS        com.apple.security.cs.allow-unsigned-executable-memory com.apple.security.cs.disable-library-validation com.apple.security.get-task-allow)

juce_generate_juce_header(pluginval)

target_compile_features(pluginval PRIVATE cxx_std_20)

set_target_properties(pluginval PROPERTIES
    C_VISIBILITY_PRESET hidden
    CXX_VISIBILITY_PRESET hidden)

set(SourceFiles
    source/CommandLine.h
    source/CrashHandler.h
    source/MainComponent.h
    source/PluginTests.h
    source/PluginvalSettings.h
    source/ReportWriter.h
    source/SettingsParser.h
    source/SettingsSerializer.h
    source/TestUtilities.h
    source/Validator.h
    source/acceptance/TestConfig.h
    source/acceptance/TestConfig.cpp
    source/acceptance/AcceptanceTest.h
    source/acceptance/AcceptanceTest.cpp
    source/acceptance/ReferenceComparator.h
    source/acceptance/ReferenceComparator.cpp
    source/acceptance/TestReporter.h
    source/acceptance/TestReporter.cpp
    source/CommandLine.cpp
    source/CrashHandler.cpp
    source/Main.cpp
    source/MainComponent.cpp
    source/PluginTests.cpp
    source/ReportWriter.cpp
    source/SettingsParser.cpp
    source/SettingsSerializer.cpp
    source/tests/BasicTests.cpp
    source/tests/LocaleTest.cpp
    source/tests/BusTests.cpp
    source/tests/EditorTests.cpp
    source/tests/ExtremeTests.cpp
    source/tests/ParameterFuzzTests.cpp
    source/TestUtilities.cpp
    source/Validator.cpp)

target_sources(pluginval PRIVATE ${SourceFiles})
source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR}/source PREFIX Source FILES ${SourceFiles})

# Add VST3 validator runner sources to pluginval (extracts embedded binary at runtime)
if(PLUGINVAL_VST3_VALIDATOR)
    set(VST3ValidatorFiles
        source/vst3validator/VST3ValidatorRunner.h
        source/vst3validator/VST3ValidatorRunner.cpp
    )
    target_sources(pluginval PRIVATE ${VST3ValidatorFiles})
    source_group("source/vst3validator" FILES ${VST3ValidatorFiles})
endif()

if (DEFINED ENV{VST2_SDK_DIR})
    target_compile_definitions(pluginval PRIVATE
        JUCE_PLUGINHOST_VST=1)
endif()

target_compile_definitions(pluginval PRIVATE
    JUCE_PLUGINHOST_AU=1
    JUCE_PLUGINHOST_LADSPA=1
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_LV2=1
    JUCE_USE_CURL=0
    JUCE_WEB_BROWSER=0
    JUCE_MODAL_LOOPS_PERMITTED=1
    JUCE_GUI_BASICS_INCLUDE_XHEADERS=1
    $<$<BOOL:${PLUGINVAL_ENABLE_RTCHECK}>:PLUGINVAL_ENABLE_RTCHECK=1>
    $<$<BOOL:${PLUGINVAL_VST3_VALIDATOR}>:PLUGINVAL_VST3_VALIDATOR=1>
    VERSION="${CURRENT_VERSION}")


if(MSVC AND NOT CMAKE_MSVC_RUNTIME_LIBRARY)
    # Default to statically linking the runtime libraries
    set_property(TARGET pluginval PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

target_link_libraries(pluginval PRIVATE
    juce::juce_audio_devices
    juce::juce_audio_processors
    juce::juce_audio_utils
    juce::juce_recommended_warning_flags
    magic_enum
    CLI11::CLI11
    nlohmann_json::nlohmann_json)

target_include_directories(pluginval PRIVATE "${xxHash_SOURCE_DIR}")

if (${CMAKE_SYSTEM_NAME} MATCHES "Linux")
    target_link_libraries(pluginval PRIVATE
        -static-libstdc++)
endif()

# Embed the SDK's validator binary into pluginval
if(PLUGINVAL_VST3_VALIDATOR)
    set(VSTVALIDATOR_HEADER "${CMAKE_BINARY_DIR}/generated/vstvalidator_data.h")
    add_custom_command(
        OUTPUT "${VSTVALIDATOR_HEADER}"
        COMMAND ${CMAKE_COMMAND}
            -DINPUT_FILE=$<TARGET_FILE:validator>
            -DOUTPUT_FILE=${VSTVALIDATOR_HEADER}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/GenerateBinaryHeader.cmake
        DEPENDS validator
        COMMENT "Embedding vstvalidator binary into header...")

    target_sources(pluginval PRIVATE "${VSTVALIDATOR_HEADER}")
    target_include_directories(pluginval PRIVATE "${CMAKE_BINARY_DIR}/generated")
endif()

if (PLUGINVAL_ENABLE_RTCHECK)
    target_link_libraries(pluginval PRIVATE
        rtcheck)

    if (APPLE)
        # The dylib is copied into the app bundle (below), so also look for it there.
        # Otherwise the only rpath is the build tree's, and the app only starts on the
        # machine that built it.
        set_target_properties(pluginval PROPERTIES BUILD_RPATH "@executable_path/../Libraries")

        add_custom_command(TARGET pluginval POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E echo "Executable path: $<TARGET_FILE_DIR:pluginval>")
        add_custom_command(TARGET pluginval POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy
                    $<TARGET_FILE:rtcheck>
                    $<TARGET_FILE_DIR:pluginval>/../Libraries/librtcheck.dylib)
    endif ()
endif()

if (pluginval_IS_TOP_LEVEL)
    set (cmdline_docs_out "${CMAKE_CURRENT_LIST_DIR}/docs/Command line options.md")

    add_custom_command (OUTPUT "${cmdline_docs_out}"
                        COMMAND pluginval --help > "${cmdline_docs_out}"
                        COMMENT "Regenerating Command line options.md..."
                        USES_TERMINAL)
    add_custom_target (PluginvalDocs DEPENDS "${cmdline_docs_out}")
else()
    # Custom pluginval CLI target
    set(PLUGINVAL_STRICTNESS_LEVEL 10 CACHE STRING "Pluginval --strictness argument (1-10)")
    set_property(CACHE PLUGINVAL_STRICTNESS_LEVEL PROPERTY STRINGS 1 2 3 4 5 6 7 8 9 10)

    # Set the target based on the platform
    # Makes the assumption both are being built
    if(APPLE)
        set(PLUGINVAL_TARGET "${CMAKE_PROJECT_NAME}_AU")
    else()
        set(PLUGINVAL_TARGET "${CMAKE_PROJECT_NAME}_VST3")
    endif()

    # An umbrella/multi-product project has no ${CMAKE_PROJECT_NAME}_AU target, so skip instead of hard-erroring.
    if (TARGET ${PLUGINVAL_TARGET})
        get_target_property(artefact ${PLUGINVAL_TARGET} JUCE_PLUGIN_ARTEFACT_FILE)

        # TODO: This doesn't populate the executable in clion
        add_custom_target(${CMAKE_PROJECT_NAME}_pluginval_cli
                COMMAND $<TARGET_FILE:pluginval>
                validate
                --strictness-level 10
                ${artefact}
                DEPENDS pluginval ${PLUGINVAL_TARGET}
                COMMENT "Run pluginval CLI with strict validation")
    endif()
endif()

# In-repo dogfood plugins + acceptance self-tests.
if (PLUGINVAL_BUILD_TEST_PLUGINS)
    enable_testing()
    add_subdirectory(tests/test_plugins/tone_generator)
    add_subdirectory(tests/test_plugins/gain)
    add_subdirectory(tests/test_plugins/playhead_probe)
    add_subdirectory(tests/test_plugins/discrete_params)
    add_subdirectory(tests/acceptance)
endif()
