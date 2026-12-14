cmake_minimum_required(VERSION 3.25)
project(HksrCharacterFramework VERSION 3.0.0 LANGUAGES C CXX RC)

if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "CharacterFramework requires an x64 MSVC-compatible Windows toolchain")
endif()

include(cmake/SdkDependency.cmake)
include(cmake/Dependencies.cmake)
include(CTest)
include(cmake/Sources.cmake)
include(cmake/Localization.cmake)
option(HKSR_DEVELOPMENT "Enable development control and optional observation bridge" OFF)
set(HKSR_VERSION_PRERELEASE "" CACHE STRING "Optional prerelease label (defaults to 'dev' when HKSR_DEVELOPMENT=ON)")
set(HKSR_BUILD_ID "" CACHE STRING "Optional build identifier (defaults to git short SHA or manifest hash)")

if(HKSR_BUILD_ID STREQUAL "")
    execute_process(
        COMMAND git -C "${CMAKE_CURRENT_SOURCE_DIR}" rev-parse --short HEAD
        OUTPUT_VARIABLE _hksr_fw_git_sha
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET
        RESULT_VARIABLE _hksr_fw_git_res)
    if(_hksr_fw_git_res EQUAL 0 AND NOT _hksr_fw_git_sha STREQUAL "")
        execute_process(
            COMMAND git -C "${CMAKE_CURRENT_SOURCE_DIR}" status --porcelain
            OUTPUT_VARIABLE _hksr_fw_git_dirty
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET
            RESULT_VARIABLE _hksr_fw_git_dirty_res)
        if(_hksr_fw_git_dirty_res EQUAL 0 AND NOT _hksr_fw_git_dirty STREQUAL "")
            set(HKSR_FRAMEWORK_BUILD_ID "g${_hksr_fw_git_sha}-dirty")
        else()
            set(HKSR_FRAMEWORK_BUILD_ID "g${_hksr_fw_git_sha}")
        endif()
    else()
        file(SHA256 "${CMAKE_CURRENT_SOURCE_DIR}/dependencies.json" _hksr_fw_h1)
        file(SHA256 "${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt" _hksr_fw_h2)
        file(SHA256 "${CMAKE_CURRENT_SOURCE_DIR}/include/hksr/framework/assets/CharacterPackage.hpp" _hksr_fw_h3)
        string(SHA256 _hksr_fw_combined "${PROJECT_VERSION}:${_hksr_fw_h1}:${_hksr_fw_h2}:${_hksr_fw_h3}")
        string(SUBSTRING "${_hksr_fw_combined}" 0 8 _hksr_fw_short)
        set(HKSR_FRAMEWORK_BUILD_ID "h${_hksr_fw_short}")
    endif()
else()
    set(HKSR_FRAMEWORK_BUILD_ID "${HKSR_BUILD_ID}")
endif()
if(NOT HKSR_VERSION_PRERELEASE STREQUAL "")
    set(HKSR_FRAMEWORK_PRERELEASE "${HKSR_VERSION_PRERELEASE}")
elseif(HKSR_DEVELOPMENT)
    set(HKSR_FRAMEWORK_PRERELEASE "dev")
else()
    set(HKSR_FRAMEWORK_PRERELEASE "")
endif()
if(NOT HKSR_FRAMEWORK_PRERELEASE STREQUAL "")
    set(HKSR_FRAMEWORK_DISPLAY_VERSION "${PROJECT_VERSION}-${HKSR_FRAMEWORK_PRERELEASE}+${HKSR_FRAMEWORK_BUILD_ID}")
    set(HKSR_FRAMEWORK_FILE_FLAGS "VS_FF_PRERELEASE")
else()
    set(HKSR_FRAMEWORK_DISPLAY_VERSION "${PROJECT_VERSION}")
    set(HKSR_FRAMEWORK_FILE_FLAGS "0")
endif()

add_library(framework_minhook STATIC
    "${hksr_minhook_SOURCE_DIR}/src/buffer.c" "${hksr_minhook_SOURCE_DIR}/src/hook.c"
    "${hksr_minhook_SOURCE_DIR}/src/trampoline.c" "${hksr_minhook_SOURCE_DIR}/src/hde/hde64.c")
target_include_directories(framework_minhook PUBLIC "${hksr_minhook_SOURCE_DIR}/include")
add_library(framework_imgui STATIC
    "${hksr_imgui_SOURCE_DIR}/imgui.cpp" "${hksr_imgui_SOURCE_DIR}/imgui_draw.cpp"
    "${hksr_imgui_SOURCE_DIR}/imgui_tables.cpp" "${hksr_imgui_SOURCE_DIR}/imgui_widgets.cpp"
    "${hksr_imgui_SOURCE_DIR}/misc/cpp/imgui_stdlib.cpp"
    "${hksr_imgui_SOURCE_DIR}/backends/imgui_impl_dx11.cpp" "${hksr_imgui_SOURCE_DIR}/backends/imgui_impl_win32.cpp")
target_include_directories(framework_imgui PUBLIC "${hksr_imgui_SOURCE_DIR}")

function(framework_target target)
    target_compile_features(${target} PUBLIC cxx_std_17)
    target_compile_options(${target} PRIVATE /W4 /WX /utf-8)
    target_include_directories(${target} PUBLIC include)
endfunction()

add_library(CharacterContent STATIC ${HKSR_CONTENT_SOURCES})
framework_target(CharacterContent)
target_link_libraries(CharacterContent PRIVATE framework_json)
target_include_directories(CharacterContent PUBLIC "$<TARGET_PROPERTY:Hksr::Api,INTERFACE_INCLUDE_DIRECTORIES>")

add_library(CharacterRuntime STATIC ${HKSR_RUNTIME_SOURCES})
framework_target(CharacterRuntime)
target_compile_definitions(CharacterRuntime PUBLIC HKSR_DEVELOPMENT=$<BOOL:${HKSR_DEVELOPMENT}>)
target_link_libraries(CharacterRuntime PRIVATE framework_json)
target_link_libraries(CharacterRuntime PUBLIC Hksr::Api CharacterContent)

add_library(CharacterHttp STATIC src/http/HttpControl.cpp src/http/HttpProtocol.cpp src/http/HttpSettings.cpp)
framework_target(CharacterHttp)
target_link_libraries(CharacterHttp PRIVATE framework_json framework_httplib)
target_compile_definitions(CharacterHttp PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
target_link_libraries(CharacterHttp PUBLIC CharacterRuntime PRIVATE ws2_32 crypt32)

add_library(CharacterUi STATIC ${HKSR_UI_SOURCES} ${LOCALE_GENERATED})
add_dependencies(CharacterUi FrameworkLocales)
target_include_directories(CharacterUi PUBLIC "${LOCALE_OUTPUT}")
framework_target(CharacterUi)
target_compile_definitions(CharacterUi PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
target_compile_definitions(CharacterUi PUBLIC HKSR_DEVELOPMENT=$<BOOL:${HKSR_DEVELOPMENT}>)
target_link_libraries(CharacterUi PUBLIC CharacterRuntime PRIVATE framework_imgui framework_minhook
    d3d11 dxgi d3dcompiler dwmapi imm32)

configure_file(cmake/Version.rc.in "${CMAKE_CURRENT_BINARY_DIR}/Version.rc" @ONLY)
add_library(CharacterFramework SHARED src/host/Extension.cpp "${CMAKE_CURRENT_BINARY_DIR}/Version.rc")
target_compile_definitions(CharacterFramework PRIVATE
    HKSR_DEVELOPMENT=$<BOOL:${HKSR_DEVELOPMENT}>
    HKSR_FRAMEWORK_DISPLAY_VERSION="${HKSR_FRAMEWORK_DISPLAY_VERSION}")
if(HKSR_DEVELOPMENT)
    target_sources(CharacterFramework PRIVATE tools/DevelopmentControl.cpp tools/ExternalPackageInputs.cpp
        tools/VisualProgramInputs.cpp)
    target_link_libraries(CharacterFramework PRIVATE framework_json)
endif()
framework_target(CharacterFramework)
set_target_properties(CharacterFramework PROPERTIES OUTPUT_NAME Hksr.CharacterFramework)
target_link_libraries(CharacterFramework PRIVATE CharacterUi CharacterHttp)
# Refresh even when only the SDK implementation changed and its import library
# did not: POST_BUILD alone leaves an old DLL beside consumer tests.
add_custom_target(FrameworkSdkRuntime ALL
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Hksr::Api>" "$<TARGET_FILE_DIR:CharacterFramework>")
add_custom_target(FrameworkExplorationControllerAsset ALL
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:CharacterFramework>/Assets"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/exploration-base-controller.bundle"
        "$<TARGET_FILE_DIR:CharacterFramework>/Assets/exploration-base-controller.bundle")
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/assets/archetypes")
    add_custom_target(FrameworkArchetypeAssets ALL
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:CharacterFramework>/Assets/archetypes"
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/assets/archetypes"
            "$<TARGET_FILE_DIR:CharacterFramework>/Assets/archetypes")
    add_dependencies(FrameworkExplorationControllerAsset FrameworkArchetypeAssets)
endif()
add_custom_target(FrameworkBuiltinActionPackages ALL
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/ActionPackages"
        "$<TARGET_FILE_DIR:CharacterFramework>/ActionPackages")
add_dependencies(CharacterRuntime FrameworkSdkRuntime FrameworkExplorationControllerAsset FrameworkBuiltinActionPackages)

if(BUILD_TESTING)
    add_executable(SecondaryMotionContentTests tests/assets/SecondaryMotionContentTests.cpp)
    framework_target(SecondaryMotionContentTests)
    target_link_libraries(SecondaryMotionContentTests PRIVATE CharacterContent framework_json)
    add_test(NAME framework.secondary-motion-content COMMAND SecondaryMotionContentTests)

    add_executable(FollowControllerTests tests/character/FollowControllerTests.cpp)
    framework_target(FollowControllerTests)
    target_link_libraries(FollowControllerTests PRIVATE CharacterRuntime)
    add_test(NAME framework.follow-controller COMMAND FollowControllerTests)

    add_executable(CharacterNpcActionPackageTests tests/catalog/NpcActionPackageTests.cpp)
    framework_target(CharacterNpcActionPackageTests)
    target_link_libraries(CharacterNpcActionPackageTests PRIVATE CharacterRuntime framework_json)
    add_test(NAME framework.npc-action-packages COMMAND CharacterNpcActionPackageTests)

    add_library(FrameworkScriptFixtures STATIC tests/support/LegacyScriptFixture.cpp)
    framework_target(FrameworkScriptFixtures)
    target_link_libraries(FrameworkScriptFixtures PRIVATE framework_json PUBLIC CharacterRuntime)

    add_executable(CharacterHostIoTests tests/host/HostIoTests.cpp)
    framework_target(CharacterHostIoTests)
    target_link_libraries(CharacterHostIoTests PRIVATE CharacterRuntime)
    add_test(NAME framework.host-io COMMAND CharacterHostIoTests)
    set_tests_properties(framework.host-io PROPERTIES TIMEOUT 10)

    add_test(NAME framework.locale-resources COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/ui/test_localization_generator.py")
    add_test(NAME framework.module-boundaries COMMAND ${CMAKE_COMMAND} -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckBoundaries.cmake")

    if(HKSR_DEVELOPMENT)
        add_executable(DevelopmentControlTests tests/development/DevelopmentControlTestMain.cpp
            tests/development/DevelopmentControlTests.cpp tools/DevelopmentControl.cpp tools/ExternalPackageInputs.cpp
            tests/development/ExternalPackageControlTests.cpp
            tests/development/VisualProgramInputsTests.cpp tools/VisualProgramInputs.cpp)
        framework_target(DevelopmentControlTests)
        target_link_libraries(DevelopmentControlTests PRIVATE framework_json CharacterRuntime)
        add_test(NAME framework.development-control COMMAND DevelopmentControlTests)
    endif()

    add_executable(CharacterHttpTests tests/http/HttpTests.cpp)
    framework_target(CharacterHttpTests)
    target_link_libraries(CharacterHttpTests PRIVATE framework_json framework_httplib)
    target_compile_definitions(CharacterHttpTests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
    target_link_libraries(CharacterHttpTests PRIVATE CharacterHttp ws2_32 crypt32)
    add_test(NAME framework.http COMMAND CharacterHttpTests)
    set_tests_properties(framework.http PROPERTIES TIMEOUT 30)

    add_executable(LocatedPackageInputsTests tests/assets/LocatedPackageInputsTests.cpp)
    framework_target(LocatedPackageInputsTests)
    target_link_libraries(LocatedPackageInputsTests PRIVATE CharacterContent framework_json)
    add_test(NAME framework.located-package-inputs COMMAND LocatedPackageInputsTests)

    add_executable(IndependentPackageTests tests/assets/IndependentPackageTests.cpp)
    framework_target(IndependentPackageTests)
    target_link_libraries(IndependentPackageTests PRIVATE CharacterContent framework_json)
    add_test(NAME framework.independent-packages COMMAND IndependentPackageTests)

    add_executable(ExternalPackageRestoreTests tests/layout/ExternalPackageRestoreTests.cpp)
    framework_target(ExternalPackageRestoreTests)
    target_link_libraries(ExternalPackageRestoreTests PRIVATE CharacterRuntime Hksr::NativeSupport framework_json)
    add_test(NAME framework.external-package-restore COMMAND ExternalPackageRestoreTests)

    add_executable(CharacterContentTests tests/assets/ContentTests.cpp)
    framework_target(CharacterContentTests)
    target_link_libraries(CharacterContentTests PRIVATE framework_json CharacterContent)
    add_test(NAME framework.content COMMAND CharacterContentTests)

    add_executable(CharacterExpressionProfileTests tests/expressions/ExpressionProfileTests.cpp)
    framework_target(CharacterExpressionProfileTests)
    target_link_libraries(CharacterExpressionProfileTests PRIVATE CharacterRuntime framework_json)
    add_test(NAME framework.expression-profile COMMAND CharacterExpressionProfileTests)

    add_executable(CharacterRuntimeTests ${HKSR_RUNTIME_TEST_SOURCES})
    target_compile_definitions(CharacterRuntimeTests PRIVATE HKSR_PROFILE_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/PresentationProfiles")
    framework_target(CharacterRuntimeTests)
    target_link_libraries(CharacterRuntimeTests PRIVATE framework_json FrameworkScriptFixtures Hksr::NativeSupport)
    # The integration fixtures drive several full scene snapshots on one thread.
    target_link_options(CharacterRuntimeTests PRIVATE /STACK:4194304)
    add_test(NAME framework.runtime COMMAND CharacterRuntimeTests)

    add_executable(ActorModelScopesTests tests/presentation/model/ActorModelScopesTests.cpp)
    framework_target(ActorModelScopesTests)
    target_link_libraries(ActorModelScopesTests PRIVATE FrameworkScriptFixtures framework_json)
    add_test(NAME framework.model-scopes COMMAND ActorModelScopesTests)

    add_executable(VisualBodyResourcesTests tests/presentation/scene/VisualBodyResourcesTests.cpp)
    framework_target(VisualBodyResourcesTests)
    target_link_libraries(VisualBodyResourcesTests PRIVATE CharacterRuntime)
    add_test(NAME framework.body-resources COMMAND VisualBodyResourcesTests)

    add_executable(TaskHeaderBoundaryTests
        tests/tasks/TaskHeaderBoundaryTests.cpp
        tests/presentation/scene/VisualProgramHeaderTests.cpp)
    framework_target(TaskHeaderBoundaryTests)
    target_link_libraries(TaskHeaderBoundaryTests PRIVATE CharacterRuntime)
    add_test(NAME framework.kernel-headers COMMAND TaskHeaderBoundaryTests)

    add_executable(ActorTimingScopeTests tests/presentation/timing/ActorTimingScopeTests.cpp)
    framework_target(ActorTimingScopeTests)
    target_link_libraries(ActorTimingScopeTests PRIVATE FrameworkScriptFixtures framework_json)
    add_test(NAME framework.actor-timing COMMAND ActorTimingScopeTests)

    add_executable(ActorBgmScopesTests tests/presentation/audio/ActorBgmScopesTests.cpp)
    framework_target(ActorBgmScopesTests)
    target_link_libraries(ActorBgmScopesTests PRIVATE FrameworkScriptFixtures framework_json)
    add_test(NAME framework.actor-bgm-sync COMMAND ActorBgmScopesTests)

    add_executable(ActorVoicePlayerTests tests/presentation/audio/ActorVoicePlayerTests.cpp)
    framework_target(ActorVoicePlayerTests)
    target_link_libraries(ActorVoicePlayerTests PRIVATE CharacterRuntime)
    add_test(NAME framework.actor-voice COMMAND ActorVoicePlayerTests)

    add_executable(ActorRenderingScopeTests tests/presentation/model/ActorRenderingScopeTests.cpp)
    framework_target(ActorRenderingScopeTests)
    target_link_libraries(ActorRenderingScopeTests PRIVATE FrameworkScriptFixtures framework_json)
    add_test(NAME framework.actor-rendering COMMAND ActorRenderingScopeTests)

    add_executable(VisualLayoutTests tests/presentation/effects/VisualLayoutTests.cpp)
    framework_target(VisualLayoutTests)
    target_link_libraries(VisualLayoutTests PRIVATE FrameworkScriptFixtures framework_json)
    add_test(NAME framework.effect-layout COMMAND VisualLayoutTests)

    add_executable(CharacterPresentTests tests/ui/PresentTests.cpp)
    framework_target(CharacterPresentTests)
    target_link_libraries(CharacterPresentTests PRIVATE CharacterUi)
    add_test(NAME framework.present COMMAND CharacterPresentTests)

    add_executable(CharacterOverlayTests tests/ui/OverlayTests.cpp tests/ui/MenuPreviewTests.cpp
        tests/ui/LocalizationTests.cpp tests/ui/MouseModeTests.cpp tests/ui/TaskInputDraftTests.cpp)
    framework_target(CharacterOverlayTests)
    target_link_libraries(CharacterOverlayTests PRIVATE CharacterUi framework_imgui windowscodecs ole32)
    add_test(NAME framework.ui COMMAND CharacterOverlayTests)

    add_executable(CharacterExtensionTests tests/host/ExtensionTests.cpp)
    framework_target(CharacterExtensionTests)
    add_dependencies(CharacterExtensionTests CharacterFramework)
    if(HKSR_DEVELOPMENT)
        add_test(NAME framework.dll COMMAND CharacterExtensionTests "$<TARGET_FILE:CharacterFramework>" research)
    else()
        add_test(NAME framework.dll COMMAND CharacterExtensionTests "$<TARGET_FILE:CharacterFramework>" runtime)
    endif()
endif()

install(TARGETS CharacterFramework RUNTIME DESTINATION .)
# Hksr.Api.dll is owned and distributed exclusively by HksrModHost so multiple
# plugins never ship conflicting SDK copies. Local build/CTest still copies
# Hksr.Api.dll into the build directory for standalone test execution.
install(FILES LICENSE DESTINATION .)
install(FILES "${hksr_imgui_SOURCE_DIR}/LICENSE.txt" DESTINATION licenses/imgui)
install(FILES "${hksr_minhook_SOURCE_DIR}/LICENSE.txt" DESTINATION licenses/minhook)
install(FILES "${hksr_json_SOURCE_DIR}/LICENSE.MIT" DESTINATION licenses/nlohmann-json)
install(FILES "${hksr_httplib_SOURCE_DIR}/LICENSE" DESTINATION licenses/cpp-httplib)
install(FILES http-settings.example.cfg DESTINATION .)
install(DIRECTORY PresentationProfiles/ DESTINATION PresentationProfiles FILES_MATCHING PATTERN "*.json")
install(DIRECTORY ActionCatalog/ DESTINATION ActionCatalog FILES_MATCHING PATTERN "*.json")
install(DIRECTORY ActionPackages/ DESTINATION ActionPackages FILES_MATCHING PATTERN "*.json")
install(FILES ActionPackages/README.md DESTINATION ActionPackages)
install(FILES AudioCatalog/events.json DESTINATION AudioCatalog)
install(FILES assets/exploration-base-controller.bundle DESTINATION Assets)
install(DIRECTORY assets/archetypes/ DESTINATION Assets/archetypes OPTIONAL)
install(DIRECTORY Scripts/ DESTINATION Scripts FILES_MATCHING PATTERN "*.json"
    PATTERN "*.sources.json" EXCLUDE)
install(FILES docs/http-api.md docs/openapi.json docs/application-services.md docs/source-policy.md docs/presentation-profiles.md docs/visual-programs.md docs/task-runtime.md docs/secondary-motion.md docs/rendering-operations.md docs/effect-layouts.md docs/exploration-controller.md DESTINATION docs)
install(FILES docs/script-api.md docs/script-api.d.ts DESTINATION docs)
install(FILES docs/examples/standby.script.json DESTINATION docs/examples)
install(FILES README.zh-CN.md README.en.md FORMAT.md DESTINATION .)
include(cmake/Distribution.cmake)
