# MkUI Designer (exe MkUI): SDL3 window + Dear ImGui (docking) + the mkui runtime, drawn with mkui::tessellate on SDL_Renderer.
# Build output goes to <build folder>/bin/ with the executable and the manifest mealkit-tool.txt together → put that folder in
# %LOCALAPPDATA%\MealKit\tools\ui\, or open MkEditor with --tool-path <build folder>/bin and it appears in the [Tools] menu.

# SDL3 (static, without tests/examples)
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_TESTS OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../third_party/SDL ${CMAKE_CURRENT_BINARY_DIR}/SDL EXCLUDE_FROM_ALL)

set(imgui_dir ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/imgui)
add_library(mkui_imgui STATIC
    ${imgui_dir}/imgui.cpp ${imgui_dir}/imgui_draw.cpp ${imgui_dir}/imgui_tables.cpp ${imgui_dir}/imgui_widgets.cpp
    ${imgui_dir}/backends/imgui_impl_sdl3.cpp ${imgui_dir}/backends/imgui_impl_sdlrenderer3.cpp)
target_include_directories(mkui_imgui PUBLIC ${imgui_dir} ${imgui_dir}/backends)
target_link_libraries(mkui_imgui PUBLIC SDL3::SDL3-static)

# Tool kit (MkKit, copied into third_party/mkkit with that repo's tools/vendor.ps1): look, widgets, language, window shell
set(MKKIT_IMGUI_TARGET mkui_imgui)
set(MKKIT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/mkkit" CACHE PATH "MkKit sources (a checkout while working on both)")
add_subdirectory(${MKKIT_DIR} ${CMAKE_CURRENT_BINARY_DIR}/mkkit)

# Everything but main(), once for the app and its tests
add_library(mkui_app OBJECT App.h AppShared.h App.cpp AppInspector.cpp AppLibrary.cpp AppValues.cpp AppPreview.cpp AppEdit.cpp AppTheme.cpp AppCheck.cpp AppTimeline.cpp AppRuntime.cpp AppPen.cpp AppImport.cpp AppScreens.cpp AppIcons.cpp AppWork.cpp AppWords.cpp AppTabs.cpp Drive.cpp MadeUp.cpp Checks.h Checks.cpp WriteCheck.cpp Convert.cpp Picture.cpp ThemeRename.h ThemeRename.cpp FileWork.h FileWork.cpp PenpotServer.h PenpotServer.cpp Strings.h)
target_link_libraries(mkui_app PUBLIC mkui mkui_imgui mkkit_sdl_app mkcontract_client SDL3::SDL3-static) # mkcontract_client: live connection to running games
if(WIN32)
    target_link_libraries(mkui_app PUBLIC ws2_32) # Penpot plugin server sockets
endif()
add_executable(MkUI WIN32 main.cpp)
target_link_libraries(MkUI PRIVATE mkui_app)
# Penpot plugin files (penpot-plugin/dist, committed) next to the exe as penpot/: the Designer serves them
add_custom_command(TARGET MkUI POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/../penpot-plugin/dist ${CMAKE_BINARY_DIR}/bin/penpot)
install(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/../penpot-plugin/dist/ DESTINATION penpot)
if(MSVC)
    target_compile_options(mkui_app PRIVATE /W4 /permissive- /utf-8)
    target_compile_options(MkUI PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(mkui_app PRIVATE -Wall -Wextra)
    target_compile_options(MkUI PRIVATE -Wall -Wextra)
endif()
set_target_properties(MkUI PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
foreach(config Debug Release RelWithDebInfo MinSizeRel)
    string(TOUPPER ${config} upper)
    set_target_properties(MkUI PROPERTIES RUNTIME_OUTPUT_DIRECTORY_${upper} ${CMAKE_BINARY_DIR}/bin)
endforeach()
if(MKUI_BUILD_TESTS)
    # Every tr() text of the app has its line in every strings/<code>.txt (engine docs/TOOL_DESIGN.md section 4)
    add_executable(mkui_strings_test ../tests/StringsTest.cpp)
    target_include_directories(mkui_strings_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(mkui_strings_test PRIVATE mkkit_strings)
    target_compile_definitions(mkui_strings_test PRIVATE TOOL_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}" STRINGS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../strings")
    if(MSVC)
        target_compile_options(mkui_strings_test PRIVATE /W4 /permissive- /utf-8)
    endif()
    add_test(NAME mkui_strings_test COMMAND mkui_strings_test)
    # What the Designer does with files and values, without a window
    add_executable(mkui_tool_tests ../tests/ToolTests.cpp)
    target_include_directories(mkui_tool_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(mkui_tool_tests PRIVATE mkui_app)
    target_compile_definitions(mkui_tool_tests PRIVATE SDL_MAIN_HANDLED TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/../third_party/pretendard/Pretendard-Regular.ttf")
    if(MSVC)
        target_compile_options(mkui_tool_tests PRIVATE /W4 /permissive- /utf-8)
    else()
        target_compile_options(mkui_tool_tests PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME mkui_tool_tests COMMAND mkui_tool_tests)
    # Broken drawings, Figma files and flow maps into their readers (mkcontract/Fuzz.h: --fuzz-seconds 600 for a longer run)
    add_executable(mkui_file_fuzz ../tests/FileFuzz.cpp)
    target_link_libraries(mkui_file_fuzz PRIVATE mkui mkcontract)
    if(MSVC)
        target_compile_options(mkui_file_fuzz PRIVATE /W4 /permissive- /utf-8)
        target_compile_definitions(mkui_file_fuzz PRIVATE _CRT_SECURE_NO_WARNINGS)
    else()
        target_compile_options(mkui_file_fuzz PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME mkui_file_fuzz COMMAND mkui_file_fuzz)
    # The Designer itself, pressed by the scripts in tests/drive (tool/Drive.cpp), each on a fresh copy of the project there
    file(GLOB drives CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/../tests/drive/*.txt)
    foreach(drive ${drives})
        get_filename_component(name ${drive} NAME_WE)
        add_test(NAME mkui_drive_${name} COMMAND ${CMAKE_COMMAND} -DMKUI=$<TARGET_FILE:MkUI> -DSCRIPT=${drive} -DWORK=${CMAKE_CURRENT_BINARY_DIR}/drive/${name}
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/../tests/drive/run.cmake)
        set_tests_properties(mkui_drive_${name} PROPERTIES TIMEOUT 120)
    endforeach()
    # The window as approved in tests/window (MkKit cmake/Golden.cmake; approve a change with MKKIT_GOLDEN_UPDATE=1)
    if(NOT CMAKE_CROSSCOMPILING) # RunGolden starts the program itself, past Wine
        include(${MKKIT_DIR}/cmake/Golden.cmake)
        mkkit_golden_test(mkui_window_dark MkUI ../tests/window/dark.png ARGS --project ../drive/project --file ui/menu.ui --frames 40 --size 1300x820)
        mkkit_golden_test(mkui_window_light MkUI ../tests/window/light.png ARGS --project ../drive/project --file ui/other.ui --frames 40 --size 1300x820 --theme light)
        mkkit_golden_test(mkui_window_contrast MkUI ../tests/window/contrast.png ARGS --project ../drive/project --file ui/menu.ui --frames 40 --size 1300x820 --theme contrast --text-size 125)
    endif()
endif()

# Manifest (version from project(mkui VERSION ...)). exe is written without an extension, .exe is appended on Windows
set(MKUI_VERSION ${PROJECT_VERSION})
configure_file(mealkit-tool.txt ${CMAKE_BINARY_DIR}/bin/mealkit-tool.txt @ONLY)
if(WIN32)
    file(READ ${CMAKE_BINARY_DIR}/bin/mealkit-tool.txt manifest)
    string(REPLACE "exe MkUI\n" "exe MkUI.exe\n" manifest "${manifest}")
    file(WRITE ${CMAKE_BINARY_DIR}/bin/mealkit-tool.txt "${manifest}")
endif()

install(TARGETS MkUI RUNTIME DESTINATION .)
# Icon font (engine docs/TOOL_DESIGN.md section 2): read from beside the executable, so it is copied there and installed with it
add_custom_command(TARGET MkUI POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
    ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/fluent-icons/FluentSystemIcons-Regular.ttf $<TARGET_FILE_DIR:MkUI>)
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/fluent-icons/FluentSystemIcons-Regular.ttf DESTINATION .)
# UI font (Pretendard), read from beside the icon font
add_custom_command(TARGET MkUI POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
    ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/pretendard/Pretendard-Regular.ttf
    ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/pretendard/Pretendard-SemiBold.ttf $<TARGET_FILE_DIR:MkUI>)
# Its license goes with the copy "Add a starter font" puts into a project
add_custom_command(TARGET MkUI POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
    ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/pretendard/LICENSE $<TARGET_FILE_DIR:MkUI>/Pretendard-LICENSE.txt)
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/pretendard/LICENSE DESTINATION . RENAME Pretendard-LICENSE.txt)
install(FILES
    ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/pretendard/Pretendard-Regular.ttf
    ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/pretendard/Pretendard-SemiBold.ttf DESTINATION .)
install(FILES ${CMAKE_BINARY_DIR}/bin/mealkit-tool.txt DESTINATION .)
if(MKUI_HARFBUZZ)
    install(FILES ${mkui_hb_dir}/COPYING DESTINATION . RENAME HarfBuzz-LICENSE.txt)
endif()
# Language files, read from beside the executable
mkkit_app_strings(MkUI ../strings)

# App icon on the window outside Windows, and beside the exe for the Linux .desktop entry (engine docs/TOOL_DESIGN.md section 5)
mkkit_embed_file(MkUI res/MkUI.png kAppIconPng)
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/res/MkUI.png DESTINATION .)
add_custom_command(TARGET MkUI POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_CURRENT_SOURCE_DIR}/res/MkUI.png $<TARGET_FILE_DIR:MkUI>) # in the packaged bin folder
if(WIN32)
    target_sources(MkUI PRIVATE res/MkUI.rc) # app icon (engine docs/TOOL_DESIGN.md section 5)
    # rc.exe reports no dependencies: without this a regenerated icon never reaches the exe
    set_source_files_properties(res/MkUI.rc PROPERTIES OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/res/MkUI.ico")
endif()

# Licenses of everything linked or bundled (tools/gen_notices.ps1 writes the file): beside the program, so every package has it
configure_file(${CMAKE_CURRENT_SOURCE_DIR}/../THIRD_PARTY_NOTICES.txt ${CMAKE_BINARY_DIR}/bin/THIRD_PARTY_NOTICES.txt COPYONLY)
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/../THIRD_PARTY_NOTICES.txt DESTINATION .)
if(MKUI_BUILD_TESTS)
    find_program(MK_POWERSHELL NAMES pwsh powershell)
    if(MK_POWERSHELL) # fails when a dependency has no license entry or the file is out of date
        add_test(NAME mkui_notices COMMAND ${MK_POWERSHELL} -NoProfile -ExecutionPolicy Bypass -File ${CMAKE_CURRENT_SOURCE_DIR}/../tools/gen_notices.ps1 -Check)
    else()
        message(STATUS "No PowerShell: the mkui_notices test is left out")
    endif()
endif()
