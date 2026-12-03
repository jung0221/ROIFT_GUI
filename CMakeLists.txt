cmake_minimum_required(VERSION 3.16)
# The release line is v1.1.x; v1.0.0/v1.0.1 are the prebuilt-vcpkg bundles.
# .github/workflows/release.yml bumps the patch here on every merge to main.
project(roift_gui VERSION 1.1.22 LANGUAGES C CXX)

# A configure that names no build type compiles without optimisation, and every
# per-voxel loop in the viewer is then several times slower. CI and the release
# packages pass Release explicitly; this covers a plain local configure. A parent
# project that sets the type first keeps its choice.
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING
      "Build type: Release, RelWithDebInfo, Debug or MinSizeRel" FORCE)
  message(STATUS "CMAKE_BUILD_TYPE was not set; defaulting to Release")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(GNUInstallDirs)

option(BUILD_ROIFT_GUI "Build the Qt/VTK/ITK GUI application" ON)

# Windows instalation
#
# Must run before add_subdirectory(roift): roift/CMakeLists.txt calls
# find_package(ZLIB REQUIRED), and without the prefix path set up first that
# fails outright on a toolchain-less configure.
if(WIN32)
    if(NOT DEFINED CMAKE_TOOLCHAIN_FILE)
    set(_vcpkg_candidate_1 "${CMAKE_SOURCE_DIR}/vcpkg_installed/x64-windows")
    set(_vcpkg_candidate_2 "${CMAKE_SOURCE_DIR}/build/vcpkg_installed/x64-windows")
    set(_vcpkg_root "")
    if(EXISTS "${_vcpkg_candidate_1}")
      set(_vcpkg_root "${_vcpkg_candidate_1}")
    elseif(EXISTS "${_vcpkg_candidate_2}")
      set(_vcpkg_root "${_vcpkg_candidate_2}")
    endif()

    if(_vcpkg_root)
      message(STATUS "Using local vcpkg installed root: ${_vcpkg_root}")
      list(APPEND CMAKE_PREFIX_PATH "${_vcpkg_root}")
      list(APPEND CMAKE_PREFIX_PATH "${_vcpkg_root}/share")
      list(APPEND CMAKE_INCLUDE_PATH "${_vcpkg_root}/include")
      list(APPEND CMAKE_LIBRARY_PATH "${_vcpkg_root}/lib" "${_vcpkg_root}/bin")
      file(GLOB_RECURSE _qt6_config_files RELATIVE "${_vcpkg_root}" "${_vcpkg_root}/*Qt6Config.cmake")
      if(_qt6_config_files)
        list(GET _qt6_config_files 0 _qt6_first)
        get_filename_component(_qt6_dir "${_vcpkg_root}/${_qt6_first}" DIRECTORY)
        set(Qt6_DIR "${_qt6_dir}" CACHE PATH "Qt6_DIR set from local vcpkg_installed (detected)")
        message(STATUS "Detected Qt6 config at ${Qt6_DIR}")
      else()
        if(EXISTS "${_vcpkg_root}/share/qt6" OR EXISTS "${_vcpkg_root}/share/Qt6")
          list(APPEND CMAKE_PREFIX_PATH "${_vcpkg_root}/lib/cmake")
          message(STATUS "Appended ${_vcpkg_root}/lib/cmake to CMAKE_PREFIX_PATH for Qt/other packages")
        endif()
      endif()
    else()
      message(STATUS "No local vcpkg_installed/x64-windows found. If you rely on vcpkg, provide vcpkg.cmake via -DCMAKE_TOOLCHAIN_FILE or supply system Qt/VTK.")
    endif()
  endif()
endif()

# Before add_subdirectory(roift): roift/CMakeLists.txt decides whether gft gets
# zlib by testing for ZLIB::ZLIB, and only calls find_package(ZLIB) afterwards.
# Without this, a standalone build (CI, every release package) compiles gft with
# ZLIB_NOT_FOUND and oiftrelax segfaults on any .nii.gz.
find_package(ZLIB REQUIRED)

# Include ROIFT (gft library + oiftrelax + experiments) — always built
add_subdirectory(roift)

if(BUILD_ROIFT_GUI)

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

# build output folder. Set cmake -S . -B build -DROIFT_COPY_RUNTIME=OFF to avoid copying files on every --build.
option(ROIFT_COPY_RUNTIME "Copy Qt plugins and vcpkg runtime DLLs to the build output folder" ON)

find_package(Qt6 REQUIRED COMPONENTS Widgets)

# Try enabling Qt SVG only when it is available in the same Qt installation
# used for Qt6::Widgets, avoiding mismatched modules from other prefixes.
if(DEFINED Qt6_DIR)
  set(_qt_svg_dir "${Qt6_DIR}/../Qt6Svg")
  if(EXISTS "${_qt_svg_dir}/Qt6SvgConfig.cmake")
    find_package(Qt6Svg QUIET PATHS "${Qt6_DIR}/.." NO_DEFAULT_PATH)
    message(WARNING "Qt6SvgConfig.cmake found")
  else()
    message(WARNING "Qt6SvgConfig.cmake not found")
  endif()
endif()

if(WIN32)
  get_target_property(_qt_qmake_exe Qt6::qmake IMPORTED_LOCATION)
  get_filename_component(_qt_bin_dir "${_qt_qmake_exe}" DIRECTORY)
  find_program(WINDEPLOYQT_EXECUTABLE
    NAMES windeployqt windeployqt6
    HINTS "${_qt_bin_dir}"
    NO_DEFAULT_PATH
  )

  # Not fatal. vcpkg only builds the tool when qtbase's opt-in "windeployqt"
  # feature is requested (see vcpkg.json), and a prefix without it can still
  # produce a working build — the vcpkg toolchain deploys dependent DLLs itself,
  # and cmake/Packaging.cmake takes Qt's plugins from the prefix either way.
  if(NOT WINDEPLOYQT_EXECUTABLE)
    message(WARNING "windeployqt not found (Qt bin dir: ${_qt_bin_dir}); "
                    "the build tree will not get a Qt runtime copied beside the exe")
  else()
    message(STATUS "Found windeployqt: ${WINDEPLOYQT_EXECUTABLE}")
  endif()
endif()

# Find ITK
find_package(ITK REQUIRED)
add_compile_definitions(HAVE_ITK=1)

# Directory scope so the test targets that reuse src/*.cpp see it too. src/Version.h
# is the only place that reads it; nothing in src/ spells a version out.
add_compile_definitions(ROIFT_GUI_VERSION="${PROJECT_VERSION}")

message(STATUS "Selected Qt major version: 6 (Qt6 found and required)")

# Include ITK
if (DEFINED ITK_USE_FILE)
  include(${ITK_USE_FILE})
elseif (ITK_USE_FILE)
  include(${ITK_USE_FILE})
endif()

file(GLOB SRC_FILES
    ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp
)

# Find VTK
find_package(VTK REQUIRED COMPONENTS
  CommonCore
  CommonDataModel
  FiltersCore
  FiltersGeneral
  FiltersGeometry
  FiltersModeling
  IOImage
  InteractionStyle
  RenderingCore
  RenderingFreeType
  RenderingOpenGL2
  GUISupportQt
)

# Everything but the entry point, compiled once and linked into roift_gui and into
# every window test, which would otherwise each compile the whole application.
set(APP_SOURCES ${SRC_FILES})
list(REMOVE_ITEM APP_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/main.cpp)
add_library(roift_gui_objects OBJECT ${APP_SOURCES})
target_include_directories(roift_gui_objects PUBLIC src)
target_link_libraries(roift_gui_objects PUBLIC Qt6::Widgets ${ITK_LIBRARIES} ${VTK_LIBRARIES})
if(TARGET Qt6::Svg)
  target_link_libraries(roift_gui_objects PUBLIC Qt6::Svg)
  target_compile_definitions(roift_gui_objects PUBLIC ROIFT_HAS_QT_SVG=1)
else()
  message(WARNING "Qt6 Svg module not found. NIfTI icon buttons will use non-SVG fallbacks.")
endif()
# The Visual Studio generator compiles a project's files one at a time; this is
# the one project with dozens of them, each pulling in Qt, VTK and ITK headers.
if(MSVC)
  target_compile_options(roift_gui_objects PRIVATE /MP)
endif()

# resources/roift_gui.qrc carries the window/taskbar icon (AUTORCC compiles it in).
add_executable(roift_gui src/main.cpp resources/roift_gui.qrc)

if(WIN32)
  # Exe icon + version metadata, and the GUI subsystem so no console window
  # opens behind the app. main.cpp routes --help/--version to a message box
  # when there is no console to print to.
  configure_file(packaging/windows/roift_gui.rc.in
                 "${CMAKE_CURRENT_BINARY_DIR}/roift_gui.rc" @ONLY)
  target_sources(roift_gui PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/roift_gui.rc")
  target_include_directories(roift_gui PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/packaging/windows")
  set_target_properties(roift_gui PROPERTIES WIN32_EXECUTABLE ON)
endif()

target_link_libraries(roift_gui PRIVATE roift_gui_objects)

# Off by default: these targets are only needed to run the self-tests.
option(BUILD_ROIFT_TESTS "Build the import probe and path-helper tests" OFF)
if(BUILD_ROIFT_TESTS)
  enable_testing()

  # Apart from roift_gui.exe: windeployqt replaces DLLs in the exe's folder, and
  # fails with "Cannot remove existing file" while a test linking in parallel
  # has vcpkg copying or reading the same DLLs there.
  set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/tests")

  add_executable(ui_paths_test
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/ui_paths_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UiUtils.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/RangeSlider.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Theme.cpp
  )
  target_include_directories(ui_paths_test PRIVATE src)
  target_link_libraries(ui_paths_test PRIVATE Qt6::Widgets)
  add_test(NAME ui_paths COMMAND ui_paths_test)

  add_executable(solver_network_test
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/solver_network_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/SolverNetwork.cpp
  )
  target_include_directories(solver_network_test PRIVATE src)
  target_link_libraries(solver_network_test PRIVATE Qt6::Gui ${ITK_LIBRARIES})
  add_test(NAME solver_network COMMAND solver_network_test)

  add_executable(planar_slice_test
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/planar_slice_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/PlanarSlice.cpp
  )
  target_include_directories(planar_slice_test PRIVATE src)
  add_test(NAME planar_slice COMMAND planar_slice_test)

  add_executable(seed_files_test
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/seed_files_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/SeedFiles.cpp
  )
  target_include_directories(seed_files_test PRIVATE src)
  target_link_libraries(seed_files_test PRIVATE Qt6::Core)
  add_test(NAME seed_files COMMAND seed_files_test)

  add_executable(command_line_test
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/command_line_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/CommandLine.cpp
  )
  target_include_directories(command_line_test PRIVATE src)
  target_link_libraries(command_line_test PRIVATE Qt6::Core)
  add_test(NAME command_line COMMAND command_line_test)

  add_executable(mask_edit_history_test
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/mask_edit_history_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/MaskEditHistory.cpp
  )
  target_include_directories(mask_edit_history_test PRIVATE src)
  add_test(NAME mask_edit_history COMMAND mask_edit_history_test)

  add_executable(label_table_test
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/label_table_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/LabelTable.cpp
  )
  target_include_directories(label_table_test PRIVATE src)
  target_link_libraries(label_table_test PRIVATE Qt6::Gui)
  add_test(NAME label_table COMMAND label_table_test)

  add_executable(label_ops_test
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/label_ops_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/LabelOps.cpp
  )
  target_include_directories(label_ops_test PRIVATE src)
  add_test(NAME label_ops COMMAND label_ops_test)

  add_executable(slice_fill_test
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/slice_fill_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/SliceFill.cpp
  )
  target_include_directories(slice_fill_test PRIVATE src)
  add_test(NAME slice_fill COMMAND slice_fill_test)

  add_executable(flood_fill_test
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/flood_fill_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/FloodFill.cpp
  )
  target_include_directories(flood_fill_test PRIVATE src)
  add_test(NAME flood_fill COMMAND flood_fill_test)

  add_executable(seed_slice_index_test
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/seed_slice_index_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/SeedSliceIndex.cpp
  )
  target_include_directories(seed_slice_index_test PRIVATE src)
  add_test(NAME seed_slice_index COMMAND seed_slice_index_test)

  # Runs the real oiftrelax on synthetic planes; no display.
  if(TARGET oiftrelax)
    add_executable(plane_segmentation_test
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/plane_segmentation_test.cpp
      ${CMAKE_CURRENT_SOURCE_DIR}/src/PlaneSegmentation.cpp
      ${CMAKE_CURRENT_SOURCE_DIR}/src/PlanarSlice.cpp
      ${CMAKE_CURRENT_SOURCE_DIR}/src/SeedFiles.cpp)
    target_include_directories(plane_segmentation_test PRIVATE src)
    target_link_libraries(plane_segmentation_test PRIVATE Qt6::Core ${ITK_LIBRARIES})
    add_test(NAME plane_segmentation COMMAND plane_segmentation_test $<TARGET_FILE:oiftrelax>)
  endif()

  # Reads PNG/JPEG/BMP/TIFF as images (NiftiImage, the plane mapping) and as masks
  # (readMaskVolume, hence Qt Gui for QColor); no display.
  add_executable(raster_image_test
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/raster_image_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/MaskLayers.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/NiftiImage.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/NpzVolume.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/PlanarSlice.cpp
  )
  target_include_directories(raster_image_test PRIVATE src)
  target_link_libraries(raster_image_test PRIVATE Qt6::Gui ${ITK_LIBRARIES})
  add_test(NAME raster_image COMMAND raster_image_test)

  add_executable(wheel_guard_test
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/wheel_guard_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Theme.cpp
  )
  target_include_directories(wheel_guard_test PRIVATE src)
  target_link_libraries(wheel_guard_test PRIVATE Qt6::Widgets)
  add_test(NAME wheel_guard COMMAND wheel_guard_test)
  # Needs a QApplication but no display.
  set_tests_properties(wheel_guard PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

  # The resize grip of a sidebar card: drag, minimum, double-click reset, fold.
  add_executable(collapsible_section_test
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/collapsible_section_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/CollapsibleSection.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Theme.cpp
  )
  target_include_directories(collapsible_section_test PRIVATE src)
  target_link_libraries(collapsible_section_test PRIVATE Qt6::Widgets)
  add_test(NAME collapsible_section COMMAND collapsible_section_test)
  set_tests_properties(collapsible_section PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

  # The window tests drive the whole application except its entry point, linking
  # the same roift_gui_objects as roift_gui.

  # Mask list and overlay blend.
  add_executable(mask_overlay_test ${CMAKE_CURRENT_SOURCE_DIR}/tests/mask_overlay_test.cpp)
  target_link_libraries(mask_overlay_test PRIVATE roift_gui_objects)
  add_test(NAME mask_overlay COMMAND mask_overlay_test)
  # Builds a window and reads composed slices back; no display needed.
  set_tests_properties(mask_overlay PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

  # Opens a raster image in the window and checks what the tools are handed.
  add_executable(plane_mode_gui_test ${CMAKE_CURRENT_SOURCE_DIR}/tests/plane_mode_gui_test.cpp)
  target_link_libraries(plane_mode_gui_test PRIVATE roift_gui_objects)
  add_test(NAME plane_mode_gui COMMAND plane_mode_gui_test)
  set(_plane_mode_gui_env "QT_QPA_PLATFORM=offscreen")
  if(TARGET oiftrelax)
    list(APPEND _plane_mode_gui_env "ROIFT_EXECUTABLE=$<TARGET_FILE:oiftrelax>")
  endif()
  set_tests_properties(plane_mode_gui PROPERTIES ENVIRONMENT "${_plane_mode_gui_env}")

  # Brush, erase and Clear through the window's controls, each one undo step.
  add_executable(mask_edit_gui_test ${CMAKE_CURRENT_SOURCE_DIR}/tests/mask_edit_gui_test.cpp)
  target_link_libraries(mask_edit_gui_test PRIVATE roift_gui_objects)
  add_test(NAME mask_edit_gui COMMAND mask_edit_gui_test)
  set_tests_properties(mask_edit_gui PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

  # Every action that would drop unsaved mask edits asks first.
  add_executable(mask_unsaved_prompt_test ${CMAKE_CURRENT_SOURCE_DIR}/tests/mask_unsaved_prompt_test.cpp)
  target_link_libraries(mask_unsaved_prompt_test PRIVATE roift_gui_objects)
  add_test(NAME mask_unsaved_prompt COMMAND mask_unsaved_prompt_test)
  set_tests_properties(mask_unsaved_prompt PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)

  # Crash copies of the edited mask: written, offered back, restored, removed.
  add_executable(mask_autosave_test ${CMAKE_CURRENT_SOURCE_DIR}/tests/mask_autosave_test.cpp)
  target_link_libraries(mask_autosave_test PRIVATE roift_gui_objects)
  add_test(NAME mask_autosave COMMAND mask_autosave_test)
  set_tests_properties(mask_autosave PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)

  # A saved mask keeps its image's origin, spacing and direction, and every label.
  add_executable(mask_save_geometry_test ${CMAKE_CURRENT_SOURCE_DIR}/tests/mask_save_geometry_test.cpp)
  target_link_libraries(mask_save_geometry_test PRIVATE roift_gui_objects)
  add_test(NAME mask_save_geometry COMMAND mask_save_geometry_test)
  set_tests_properties(mask_save_geometry PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

  # The label table: names, counts that follow edits, finding and picking labels.
  add_executable(label_table_gui_test ${CMAKE_CURRENT_SOURCE_DIR}/tests/label_table_gui_test.cpp)
  target_link_libraries(label_table_gui_test PRIVATE roift_gui_objects)
  add_test(NAME label_table_gui COMMAND label_table_gui_test)
  set_tests_properties(label_table_gui PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)

  # Locks and paint targets: no tool changes a locked label.
  add_executable(label_lock_gui_test ${CMAKE_CURRENT_SOURCE_DIR}/tests/label_lock_gui_test.cpp)
  target_link_libraries(label_lock_gui_test PRIVATE roift_gui_objects)
  add_test(NAME label_lock_gui COMMAND label_lock_gui_test)
  set_tests_properties(label_lock_gui PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)

  # The brush in millimetres: disc and ball on anisotropic voxels, gap-free strokes, Ctrl+wheel.
  add_executable(brush_mm_gui_test ${CMAKE_CURRENT_SOURCE_DIR}/tests/brush_mm_gui_test.cpp)
  target_link_libraries(brush_mm_gui_test PRIVATE roift_gui_objects)
  add_test(NAME brush_mm_gui COMMAND brush_mm_gui_test)
  set_tests_properties(brush_mm_gui PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)

  # Pieces, small-piece removal, relabelling a piece, swap and merge; each one undo step.
  add_executable(label_ops_gui_test ${CMAKE_CURRENT_SOURCE_DIR}/tests/label_ops_gui_test.cpp)
  target_link_libraries(label_ops_gui_test PRIVATE roift_gui_objects)
  add_test(NAME label_ops_gui COMMAND label_ops_gui_test)
  set_tests_properties(label_ops_gui PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)

  # Fill between slices in the window: one undo step, locks and "Over" respected.
  add_executable(slice_fill_gui_test ${CMAKE_CURRENT_SOURCE_DIR}/tests/slice_fill_gui_test.cpp)
  target_link_libraries(slice_fill_gui_test PRIVATE roift_gui_objects)
  add_test(NAME slice_fill_gui COMMAND slice_fill_gui_test)
  set_tests_properties(slice_fill_gui PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)

  # Fill mode in the window: slice or 3D region, one undo step, locks respected.
  add_executable(flood_fill_gui_test ${CMAKE_CURRENT_SOURCE_DIR}/tests/flood_fill_gui_test.cpp)
  target_link_libraries(flood_fill_gui_test PRIVATE roift_gui_objects)
  add_test(NAME flood_fill_gui COMMAND flood_fill_gui_test)
  set_tests_properties(flood_fill_gui PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)

  # Outlines only: the composed slice shows label edges and the image inside them.
  add_executable(mask_outline_gui_test ${CMAKE_CURRENT_SOURCE_DIR}/tests/mask_outline_gui_test.cpp)
  target_link_libraries(mask_outline_gui_test PRIVATE roift_gui_objects)
  add_test(NAME mask_outline_gui COMMAND mask_outline_gui_test)
  set_tests_properties(mask_outline_gui PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)

  # Label morphology in the window: holes, grow, shrink, smooth; one undo step each.
  add_executable(label_morphology_gui_test ${CMAKE_CURRENT_SOURCE_DIR}/tests/label_morphology_gui_test.cpp)
  target_link_libraries(label_morphology_gui_test PRIVATE roift_gui_objects)
  add_test(NAME label_morphology_gui COMMAND label_morphology_gui_test)
  set_tests_properties(label_morphology_gui PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)

  # The 3D surface builder on phantoms: labels, placement, closed edges, union colouring, cancel.
  add_executable(mask_surface_test ${CMAKE_CURRENT_SOURCE_DIR}/tests/mask_surface_test.cpp)
  target_link_libraries(mask_surface_test PRIVATE roift_gui_objects)
  add_test(NAME mask_surface COMMAND mask_surface_test)

  # Drawing with Show 3D on: one off-thread build per stroke, at its end; the camera stays.
  add_executable(draw_3d_gui_test ${CMAKE_CURRENT_SOURCE_DIR}/tests/draw_3d_gui_test.cpp)
  target_link_libraries(draw_3d_gui_test PRIVATE roift_gui_objects)
  add_test(NAME draw_3d_gui COMMAND draw_3d_gui_test)
  set_tests_properties(draw_3d_gui PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)

  # Shift+drag on the 3D view erases the selected label inside the rectangle; Shift+click locates.
  add_executable(erase_3d_gui_test ${CMAKE_CURRENT_SOURCE_DIR}/tests/erase_3d_gui_test.cpp)
  target_link_libraries(erase_3d_gui_test PRIVATE roift_gui_objects)
  add_test(NAME erase_3d_gui COMMAND erase_3d_gui_test)
  set_tests_properties(erase_3d_gui PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)

  # The slice keys from any focused widget that does not take text.
  add_executable(slice_keys_gui_test ${CMAKE_CURRENT_SOURCE_DIR}/tests/slice_keys_gui_test.cpp)
  target_link_libraries(slice_keys_gui_test PRIVATE roift_gui_objects)
  add_test(NAME slice_keys_gui COMMAND slice_keys_gui_test)
  set_tests_properties(slice_keys_gui PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)

  # A window/level drag draws once per hold interval, not once per queued move.
  add_executable(window_level_gui_test ${CMAKE_CURRENT_SOURCE_DIR}/tests/window_level_gui_test.cpp)
  target_link_libraries(window_level_gui_test PRIVATE roift_gui_objects)
  add_test(NAME window_level_gui COMMAND window_level_gui_test)
  set_tests_properties(window_level_gui PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)

  # Reads NIfTI volumes through NiftiImage: in-place .nii.gz, slices, failures; no display.
  add_executable(nifti_volume_test
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/nifti_volume_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/NiftiImage.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/NpzVolume.cpp
  )
  target_include_directories(nifti_volume_test PRIVATE src)
  target_link_libraries(nifti_volume_test PRIVATE ${ITK_LIBRARIES})
  add_test(NAME nifti_volume COMMAND nifti_volume_test)

  # Image loading in the window: inline by default, on a worker thread when enabled.
  add_executable(image_load_gui_test ${CMAKE_CURRENT_SOURCE_DIR}/tests/image_load_gui_test.cpp)
  target_link_libraries(image_load_gui_test PRIVATE roift_gui_objects)
  add_test(NAME image_load_gui COMMAND image_load_gui_test)
  set_tests_properties(image_load_gui PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

  # Masks and seeds the command line pairs with each image open on that image.
  add_executable(image_mask_pairs_gui_test ${CMAKE_CURRENT_SOURCE_DIR}/tests/image_mask_pairs_gui_test.cpp)
  target_link_libraries(image_mask_pairs_gui_test PRIVATE roift_gui_objects)
  add_test(NAME image_mask_pairs_gui COMMAND image_mask_pairs_gui_test)
  set_tests_properties(image_mask_pairs_gui PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

  # Building the window must not show any widget as a window of its own.
  add_executable(startup_window_test ${CMAKE_CURRENT_SOURCE_DIR}/tests/startup_window_test.cpp)
  target_link_libraries(startup_window_test PRIVATE roift_gui_objects)
  add_test(NAME startup_window COMMAND startup_window_test)
  set_tests_properties(startup_window PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

  add_executable(npz_import_probe
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/npz_import_probe.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/NiftiImage.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/NpzVolume.cpp
  )
  target_include_directories(npz_import_probe PRIVATE src)
  target_link_libraries(npz_import_probe PRIVATE ${ITK_LIBRARIES})
  find_package(Python3 COMPONENTS Interpreter)
  if(Python3_Interpreter_FOUND)
    add_test(NAME npz_import
      COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/scripts/npz_import_selftest.py
        $<TARGET_FILE:npz_import_probe>
    )
    # The script exits 77 when numpy/SimpleITK are missing rather than failing.
    set_tests_properties(npz_import PROPERTIES SKIP_RETURN_CODE 77)

    if(TARGET oiftrelax)
      add_test(NAME oiftrelax_nifti_gz
        COMMAND ${Python3_EXECUTABLE}
          ${CMAKE_CURRENT_SOURCE_DIR}/tests/oiftrelax_nifti_gz_test.py
          $<TARGET_FILE:oiftrelax>
      )
      add_test(NAME oiftrelax_one_slice
        COMMAND ${Python3_EXECUTABLE}
          ${CMAKE_CURRENT_SOURCE_DIR}/tests/oiftrelax_single_slice_test.py
          $<TARGET_FILE:oiftrelax> one_slice
      )
      add_test(NAME oiftrelax_header_2d
        COMMAND ${Python3_EXECUTABLE}
          ${CMAKE_CURRENT_SOURCE_DIR}/tests/oiftrelax_single_slice_test.py
          $<TARGET_FILE:oiftrelax> header_2d
      )
    endif()
  else()
    message(STATUS "BUILD_ROIFT_TESTS=ON but no Python3 interpreter: npz_import test not registered")
  endif()

  # Every window test runs with QT_QPA_PLATFORM=offscreen, and they share one
  # folder. Qt aborts at startup if the requested platform plugin is absent, and
  # windeployqt deploys only beside roift_gui, so on Windows the offscreen plugin
  # has to be put beside the test binaries. Without it the tests do not fail,
  # they hang: the aborting process sits on a Windows error dialog until CI's job
  # limit kills the whole run.
  if(WIN32 AND TARGET Qt6::QOffscreenIntegrationPlugin)
    foreach(_offscreen_consumer wheel_guard_test mask_overlay_test plane_mode_gui_test image_load_gui_test
                                image_mask_pairs_gui_test)
      add_custom_command(TARGET ${_offscreen_consumer} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory
          "$<TARGET_FILE_DIR:${_offscreen_consumer}>/platforms"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
          "$<TARGET_FILE:Qt6::QOffscreenIntegrationPlugin>"
          "$<TARGET_FILE_DIR:${_offscreen_consumer}>/platforms/"
      )
    endforeach()
  endif()
endif()

if(DEFINED _vcpkg_root AND _vcpkg_root)
  target_link_directories(roift_gui PRIVATE
    "$<$<CONFIG:Debug>:${_vcpkg_root}/debug/lib>"
    "$<$<NOT:$<CONFIG:Debug>>:${_vcpkg_root}/lib>"
  )
endif()

set_target_properties(roift_gui PROPERTIES
  AUTOMOC ON
  AUTOUIC ON
  AUTORCC ON
)

# Deploy Qt runtime files (DLLs and plugins)
if(WIN32 AND WINDEPLOYQT_EXECUTABLE AND ROIFT_COPY_RUNTIME)
  add_custom_command(TARGET roift_gui POST_BUILD
    COMMAND "${WINDEPLOYQT_EXECUTABLE}"
      --no-translations
      --no-system-d3d-compiler
      --no-opengl-sw
      "$<TARGET_FILE:roift_gui>"
    COMMENT "Running windeployqt to deploy Qt runtime files..."
  )
endif()

include(cmake/Packaging.cmake)

else() # BUILD_ROIFT_GUI=OFF
  message(STATUS "BUILD_ROIFT_GUI=OFF: skipping Qt/VTK/ITK GUI build")
endif() # BUILD_ROIFT_GUI
