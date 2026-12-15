cmake_minimum_required(VERSION 3.22)
project(DjehutiCAD VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(FRUSTLANG_ROOT "D:/FrustLang" CACHE PATH "Path to the FrustLang research repository")
set(FRUST_VCPKG_INSTALLED_DIR "D:/000 Creation Suite/apps/CreationEngine/vcpkg_installed/x64-windows" CACHE PATH "Existing LLVM/vcpkg installation used by Frust")
set(FLEX_EXECUTABLE "D:/tools/winflexbison/win_flex.exe" CACHE FILEPATH "Flex for the Frust grammar")
set(BISON_EXECUTABLE "D:/tools/winflexbison/win_bison.exe" CACHE FILEPATH "Bison for the Frust grammar")
set(FRUST_WINFLEXBISON_DIR "D:/tools/winflexbison" CACHE PATH "WinFlexBison directory")
set(OCCT_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/deps/occt-build" CACHE PATH "Pinned OCCT build used by DjehutiCAD")
set(OCCT_INCLUDE_DIR "${OCCT_ROOT}/inc")
set(OCCT_LIBRARY_DIR "${OCCT_ROOT}/win64/vc14/lib")

if(NOT TARGET juce::juce_core)
    if(DEFINED JUCE_PATH AND EXISTS "${JUCE_PATH}/CMakeLists.txt")
        add_subdirectory("${JUCE_PATH}" juce_build)
    elseif(DEFINED ENV{JUCE_PATH} AND EXISTS "$ENV{JUCE_PATH}/CMakeLists.txt")
        add_subdirectory("$ENV{JUCE_PATH}" juce_build)
    elseif(EXISTS "D:/JUCE/CMakeLists.txt")
        add_subdirectory("D:/JUCE" juce_build)
    else()
        message(FATAL_ERROR "JUCE not found. Set JUCE_PATH to a JUCE checkout.")
    endif()
endif()

if(NOT TARGET CreationDock)
    add_subdirectory("${FRUSTLANG_ROOT}/projects/03_creation_dock" creation_dock_build)
endif()
if(NOT TARGET ai_provider)
    add_subdirectory("${FRUSTLANG_ROOT}/projects/04_ai_provider" ai_provider_build)
endif()
if(NOT TARGET frate_lib)
    add_subdirectory("${FRUSTLANG_ROOT}/projects/05_frate" frust_frate_build)
endif()
if(NOT TARGET frust_lang)
    add_subdirectory("${FRUSTLANG_ROOT}/projects/01_language_paradigms/02_functional" frust_lang_build)
endif()
if(NOT TARGET frust_plugin_host)
    add_subdirectory("${FRUSTLANG_ROOT}/projects/09_frust_plugin_host" frust_plugin_host_build)
endif()

if(MSVC)
    foreach(frust_target frate_lib frust_lang frust_runtime frust_plugin_host)
        if(TARGET ${frust_target})
            target_compile_options(${frust_target} PRIVATE /FS /MP1)
        endif()
    endforeach()
endif()

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_CURRENT_SOURCE_DIR}/bin/Debug")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_CURRENT_SOURCE_DIR}/bin/Release")

juce_add_gui_app(DjehutiCAD
    PRODUCT_NAME "DjehutiCAD"
    VERSION 0.1.0
    ICON_BIG "${CMAKE_CURRENT_SOURCE_DIR}/Resources/djehuti-cad-icon-256.png"
    ICON_SMALL "${CMAKE_CURRENT_SOURCE_DIR}/Resources/djehuti-cad-icon-48.png"
)
set_target_properties(DjehutiCAD PROPERTIES OUTPUT_NAME "djehuti_cad")

juce_add_binary_data(DjehutiEngineeringData HEADER_NAME EngineeringData.h NAMESPACE EngineeringData
    SOURCES Resources/engineering-reference.json Resources/component-library-seed.json Resources/craft-stock-seed.json)
target_link_libraries(DjehutiCAD PRIVATE DjehutiEngineeringData)

# Lettering fonts: glyph outlines of PT Sans, PT Sans Narrow, Share Tech Mono and Allerta Stencil (SIL Open Font License, Resources/fonts/OFL-*.txt), generated from the .ttf files by tools/generate_font_outlines.py.
juce_add_binary_data(DjehutiFontData HEADER_NAME FontData.h NAMESPACE FontData
    SOURCES Resources/fonts/outlines.json)
target_link_libraries(DjehutiCAD PRIVATE DjehutiFontData)

target_sources(DjehutiCAD PRIVATE
    Source/Main.cpp
    Source/DjehutiCAD.h
    Source/LocalAgentApi.cpp
    Source/LocalAgentApi.h
    Source/DjehutiCAD.cpp
    Source/DjehutiMenuBarComponent.h
    Source/DjehutiMenuBarComponent.cpp
    Source/Auth/DesktopAuthSession.h
    Source/Auth/DesktopAuthSession.cpp
    Source/Auth/ProfileAvatarComponent.h
    Source/Auth/ProfileAvatarComponent.cpp
    Source/FrustEngine.h
    Source/FrustEngine.cpp
    Source/FrustExecution.h
    Source/FrustExecution.cpp
    Source/FrustPanel.h
    Source/FrustPanel.cpp
    Source/NodeCompiler.h
    Source/NodeCompiler.cpp
    Source/NodeDesignerPanel.h
    Source/NodeDesignerPanel.cpp
    Source/ProtectedCredentialStore.h
    Source/ProtectedCredentialStore.cpp
    Source/DjehutiAgent.h
    Source/DjehutiAgent.cpp
    Source/FrameResourceRing.h
    Source/Viewport3D.h
    Source/ViewportRangeChecks.cpp
    Source/ViewportRange.cpp
    Source/Viewport3D.cpp
    Source/CadReferenceGuides.cpp
    Source/CadRegionSelection.cpp
    Source/WorkspaceMenu.h
    Source/CadToolbox.h
    Source/CadDocument.h
    Source/CadDocument.cpp
    Source/CadRevolve.cpp
    Source/CadSurfaces.cpp
    Source/CadSurfaceChecks.cpp
    Source/CadSurfaceCreationChecks.cpp
    Source/CadModeling.cpp
    Source/CadText.h
    Source/CadText.cpp
    Source/CadTextChecks.cpp
    Source/CadMeshChecks.cpp
    Source/CadLayoutSourceChecks.cpp
    Source/CadModelingChecks.cpp
    Source/CadTSlot.h
    Source/CadTSlot.cpp
    Source/CadTSlotCommands.cpp
    Source/CadDinRail.h
    Source/CadDinRail.cpp
    Source/CadDinCommands.cpp
    Source/CadGear.h
    Source/CadGear.cpp
    Source/CadConstruction.h
    Source/CadConstruction.cpp
    Source/CadGearCommands.cpp
    Source/CadGearChecks.cpp
    Source/CadReplication.cpp
    Source/CadReplicationChecks.cpp
    Source/CadHole.cpp
    Source/CadHoleChecks.cpp
    Source/CadLathe.cpp
    Source/CadLatheChecks.cpp
    Source/CadChamferChecks.cpp
    Source/CadRevolveChecks.cpp
    Source/CadMechanics.h
    Source/CadMechanics.cpp
    Source/CadKinematics.h
    Source/CadKinematics.cpp
    Source/CadIkCommands.h
    Source/CadIkCommands.cpp
    Source/CadMotionRuntime.h
    Source/CadMotionRuntime.cpp
    Source/MotionLink.h
    Source/MotionLink.cpp
    Source/CadWorkspacePanel.h
    Source/SketchToolPalette.h
    Source/CadWorkspacePanel.cpp
    Source/CadSketchReferences.cpp
    Source/CadSketchSymmetry.cpp
    Source/CadSketchEditing.cpp
    Source/CadSketchSolver.cpp
    Source/CadSketchSolverChecks.cpp
    Source/CadSketchShapes.cpp
    Source/CadExpression.cpp
    Source/CadParameters.cpp
    Source/CadSketchOrder4Checks.cpp
    Source/CadFeatureParametersChecks.cpp
    Source/CadParametricCompletionChecks.cpp
    Source/CadSweepChecks.cpp
    Source/CadLoftChecks.cpp
    Source/CadSketchProfiles.cpp
    Source/CadSketchPlanes.cpp
    Source/CadSketchOrder2Checks.cpp
    Source/CadSketchOrder3Checks.cpp
    Source/CadExport.h
    Source/CadExport.cpp
    Source/CadEngineAsset.cpp
    Source/CadEngineAsset.h
    Source/CadEngineAssetChecks.cpp
    Source/CadExportMesh.h
    Source/CadExportMesh.cpp
    Source/CadInterference.h
    Source/CadInterference.cpp
    Source/CadGeometricProperties.h
    Source/CadGeometricProperties.cpp
    Source/CadMaterials.h
    Source/CadSheetStock.cpp
    Source/CadSheetStock.h
    Source/CadEngineeringCatalog.cpp
    Source/CadEngineeringCatalog.h
    Source/CadMaterialsManager.cpp
    Source/CadMaterialsManager.h
    Source/CadStockChecks.cpp
    Source/CadTestFixture.cpp
    Source/CadTestFixture.h
    Source/CadFixturesPanel.cpp
    Source/CadFixturesPanel.h
    Source/CadFixtureChecks.cpp
    Source/CadCantilever.h
    Source/CadCantilever.cpp
    Source/CadFixtureGeometry.h
    Source/CadFixtureGeometry.cpp
    Source/CadFixtureStructural.cpp
    Source/CadCantileverChecks.cpp
    Source/CadComponents.h
    Source/CadComponentGeometry.cpp
    Source/CadManufacturerImport.cpp
    Source/CadManufacturerChecks.cpp
    Source/CadComponentWorkbook.cpp
    Source/CadComponentLibrary.cpp
    Source/CadComponentDocument.cpp
    Source/CadComponentBrowser.h
    Source/CadComponentBrowser.cpp
    Source/CadComponentChecks.cpp
    Source/CadCraftStock.cpp
    Source/CadCraftStock.h
    Source/CadCraftBrowser.cpp
    Source/CadCraftBrowser.h
    Source/CadCraftChecks.cpp
    Source/CadCraftKit.h
    Source/CadCraftKit.cpp
    Source/CadMaterials.cpp
    Source/CadEngineeringUnits.h
    Source/CadEngineeringUnits.cpp
    Source/CadAnalysisCases.h
    Source/CadAnalysisCases.cpp
    Source/CadStructuralModel.h
    Source/CadStructuralModel.cpp
    Source/CadExportDialog.h
    Source/CadExportDialog.cpp
    Source/CadManufacturing.h
    Source/CadManufacturing.cpp
    Source/CadPresentation.h
    Source/CadPresentation.cpp
    Source/CadPresentationCommands.h
    Source/CadPresentationCommands.cpp
    Source/CadDrawing.h
    Source/CadDrawing.cpp
    Source/CadExplodeDialog.h
    Source/CadExplodeDialog.cpp
    Source/CadLayoutDialog.h
    Source/CadLayoutDialog.cpp
    Source/CadLayoutWorkspace.h
    Source/CadLayoutWorkspace.cpp
)

target_compile_definitions(DjehutiCAD PRIVATE
    JUCE_WEB_BROWSER=1
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    FRUSTLANG_ROOT="${FRUSTLANG_ROOT}"
    DJEHUTICAD_APP=1
)
target_include_directories(DjehutiCAD PRIVATE Source)
if(EXISTS "${OCCT_INCLUDE_DIR}/TopoDS_Shape.hxx")
    target_include_directories(DjehutiCAD PRIVATE "${OCCT_INCLUDE_DIR}")
    target_compile_definitions(DjehutiCAD PRIVATE HAVE_OCCT=1 OCCT_STATIC)
    target_link_directories(DjehutiCAD PRIVATE
        "$<$<CONFIG:Debug>:${OCCT_ROOT}/win64/vc14/libd>"
        "$<$<NOT:$<CONFIG:Debug>>:${OCCT_LIBRARY_DIR}>")
endif()
if(MSVC)
    target_compile_options(DjehutiCAD PRIVATE /FS /MP1)
endif()
target_link_libraries(DjehutiCAD PRIVATE
    CreationDock
    ai_provider
    frust_plugin_host
    juce::juce_core
    juce::juce_data_structures
    juce::juce_events
    juce::juce_graphics
    juce::juce_gui_basics
    juce::juce_gui_extra
    juce::juce_opengl
)
if(WIN32)
    target_link_libraries(DjehutiCAD PRIVATE crypt32 bcrypt)
endif()

if(EXISTS "${OCCT_INCLUDE_DIR}/TopoDS_Shape.hxx")
    target_link_libraries(DjehutiCAD PRIVATE TKernel TKMath TKG2d TKG3d TKGeomBase TKGeomAlgo TKBRep TKTopAlgo TKPrim TKMesh TKShHealing TKBO TKBool TKFillet TKOffset TKCDF TKStd TKStdL TKLCAF TKCAF TKBin TKBinL)
    # Manufacturing export: STEP and STL writers with the XCAF assembly document they use (and its dependencies).
    target_link_libraries(DjehutiCAD PRIVATE TKDESTEP TKDESTL TKBinXCAF TKXCAF TKVCAF TKV3d TKService TKHLR TKDE TKXSBase)
    if(WIN32)
        target_link_libraries(DjehutiCAD PRIVATE winmm)
    endif()
endif()

# lib3mf (3MF Consortium), pinned prebuilt SDK; see deps/README.md and deps/LIB3MF_VERSION.txt.
set(LIB3MF_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/deps/lib3mf-sdk" CACHE PATH "Pinned lib3mf SDK used for 3MF export")
if(NOT EXISTS "${LIB3MF_ROOT}/Bindings/Cpp/lib3mf_implicit.hpp")
    message(FATAL_ERROR "lib3mf SDK not found at ${LIB3MF_ROOT}. Unpack lib3mf_sdk_v2.5.0.zip there (see deps/README.md).")
endif()
target_include_directories(DjehutiCAD PRIVATE "${LIB3MF_ROOT}/Bindings/Cpp")
target_link_libraries(DjehutiCAD PRIVATE "${LIB3MF_ROOT}/Lib/lib3mf.lib")
add_custom_command(TARGET DjehutiCAD POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${LIB3MF_ROOT}/Bin/lib3mf.dll" "$<TARGET_FILE_DIR:DjehutiCAD>"
    COMMENT "Copying lib3mf.dll next to djehuti_cad.exe")

juce_generate_juce_header(DjehutiCAD)

# Portable references remain separate source assets, rather than compiled-in component geometry.
add_custom_command(TARGET DjehutiCAD POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/Resources/manufacturer-reference-library.json" "$<TARGET_FILE_DIR:DjehutiCAD>/manufacturer-reference-library.json"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/Resources/robotics-component-library.json" "$<TARGET_FILE_DIR:DjehutiCAD>/robotics-component-library.json"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/Resources/manufacturer-foundation" "$<TARGET_FILE_DIR:DjehutiCAD>/manufacturer-foundation")
